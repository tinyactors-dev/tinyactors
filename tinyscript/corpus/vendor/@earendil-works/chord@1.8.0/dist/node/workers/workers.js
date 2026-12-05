// The workers component (slice 10 §3, §4; decision "Slice 10's points"): a forked worker process per address of one
// host kind, started on demand by the route it owns, stopped when idle, never restarted by itself (R2): a crash, a
// `fatal` or a failed start leaves the address failed until `retry` or a rollout. A running worker's lost link is a
// stop its holders start a new worker after, once a minute (decision "A lost worker link is recovered from"). A stop
// asked while a start runs is that start's: the link the route refuses for the suspension, or a child that dies before
// it returned one, ends as the stop, never as a failure.
// Per address, a child's events are recorded on that child as they happen; starts and stops run one after another.
// A worker's exit is published only after its link's work ended (decision "A worker's exit is published after its
// link's work ended"): no call of an exited worker runs, and no change it made lands, once `state` says it is gone.
// Every worker is forked from the kind's worker base, bundled once by `build` (the kit: right after the server
// listens; a start waits for it, and fails when it did not build; decision "Workers start from the base code the server
// booted with").
import { awaitWithContext, BACKGROUND_CONTEXT, withAbortSignal } from "../../context/index.js";
import { ChordError } from "../../data/index.js";
import { Batch, Source } from "../../state/internal.js";
import { buildWorkerBase } from "./base.js";
import { uncrossed, uncrossedReport, } from "./control.js";
import { clearStaleLock } from "./lock.js";
import { WorkerProcess } from "./process.js";
import { runsAll, sameStart, startSetOf } from "./runs.js";
/**
 * Creates the workers component on `host`: it routes `Kind` itself (`host.route`, before `load`). Its worker base is
 * not built yet (`build`).
 */
export function createWorkers(host, Kind, options, context) {
    // Its addresses are `Address<HostKind<N, Q>>`, as the route hands them over.
    const component = new WorkersComponent(options, context);
    const route = host.route(Kind, {
        authorize: (principal, address) => {
            // A throw would reach the holder as the hold's failure: the app's error stays private.
            try {
                return options.authorize(principal, address);
            }
            catch (error) {
                options.onError({ kind: "authorize_failed", address: address.key, error });
                return false;
            }
        },
        // The address is the route's, of `Kind` (the component works on any kind's); the principal is
        // `options.principal`'s, a `P`.
        // The component's own promise (or its synchronous throw), unwrapped: its recovery relies on the route awaiting
        // exactly it (`#recoverAfter`).
        resolve: (address, routing) => component.resolve(address, routing),
        ...(options.admit === undefined ? {} : { admit: options.admit }),
    }, context);
    component.route = route;
    return component;
}
/** A forked child's runs until its start read its set. */
const READING = { kind: "reading" };
/** What a start may take from the app's start hook until `started` (the hook, fork, lock, connect): 60 s. */
const START_TIMEOUT = 60_000;
/** How long a stopping worker (or one whose link is gone) gets before its tree is killed: 5 s. */
const GRACE = 5_000;
/** How often idle workers are looked for: every second. */
const IDLE_CHECK = 1_000;
/** How long a worker idles before it is stopped unless `idleMs` says otherwise: 5 minutes. */
const IDLE_MS = 5 * 60_000;
/** How long after a recovered lost link another one fails the address: 1 minute. */
const RECOVERY_WINDOW = 60_000;
/** The public error of a start that failed. */
const START_FAILED = { message: "worker failed to start", code: "unavailable" };
/** `base` as callers see it. */
function builtOf(base) {
    return base.kind === "built" ? { kind: "built", inputs: base.base.inputs } : base;
}
class WorkersComponent {
    /** Set by `createWorkers` once the route exists. */
    route;
    state;
    #state;
    #options;
    /** The server host's store, if it has one: `openStore`'s, the one maker of a `Store`. */
    #store;
    /** What every fork's environment adds to the server's: the app's `env`, the compile cache's directory. */
    #environment;
    /** The worker base's build, started once; its outcome once it ended. */
    #building;
    #base;
    #addresses = new Map();
    /** Aborted at `close`: starts waiting in the app's `start` or for `started` end. */
    #closing = new AbortController();
    /** `#closing`'s signal as a context: what a start's waits are bounded by. */
    #closingContext = withAbortSignal(this.#closing.signal, BACKGROUND_CONTEXT);
    /** Whether the route's context closes it already (its first `resolve` attached that). */
    #routing = false;
    #idleTimer;
    constructor(options, context) {
        this.#options = options;
        this.#store = options.store;
        const { compileCache, env } = options;
        this.#environment = compileCache === undefined ? env : { NODE_COMPILE_CACHE: compileCache, ...env };
        this.#state = new WorkersState(this.#addresses, new Batch((error) => options.onError(error), undefined));
        // Its value is a `Record<string, WorkerState>`.
        this.state = this.#state;
        this.#closeWith(context);
    }
    build() {
        return this.#built().then(builtOf);
    }
    get built() {
        return this.#base === undefined ? undefined : builtOf(this.#base);
    }
    /** The worker base's build, started once. */
    #built() {
        const { entry, execArgv = [], baseDir } = this.#options;
        this.#building ??= buildWorkerBase(entry, execArgv, baseDir)
            .then(
        // Nothing is written until a fork (`file()`): a build that ends after the close touches no file.
        (base) => ({ kind: "built", base }), (error) => ({ kind: "failed", error }))
            .then((outcome) => {
            this.#base = outcome;
            return outcome;
        });
        return this.#building;
    }
    /**
     * The route's `resolve`: a failed address throws its (public) failure synchronously, nothing forks; otherwise a
     * start, after the previous child's exit.
     */
    resolve(address, routing) {
        if (!this.#routing) {
            this.#routing = true;
            this.#closeWith(routing);
        }
        const routed = this.#routed(address);
        // Thrown, not a rejected promise: the route settles it in this call, so no rejection unwinds for a rollout's
        // recovery to land in (D176).
        if (routed.failure !== undefined)
            throw uncrossed(routed.failure.error);
        if (this.#closing.signal.aborted)
            return Promise.reject(closed());
        // The queued start runs after this assignment: it reads its own record.
        const starting = {
            started: this.#enqueue(routed, () => this.#start(routed, starting, routing)),
            scripts: routed.recovering,
            stopAsked: false,
            refused: false,
            child: undefined,
        };
        routed.starting = starting;
        void starting.started.then(() => this.#settled(routed, starting), () => this.#settled(routed, starting));
        return starting.started;
    }
    async stop(address, context) {
        const suspended = this.route.suspend(address);
        const routed = this.#addresses.get(address.key);
        if (routed === undefined)
            return;
        // Only a suspension the route holds marks the start under way (the route then decides its outcome); a stop of an
        // address nobody holds stops, at its turn, whatever child that start leaves (D131).
        const marked = suspended ? routed.starting : undefined;
        if (marked !== undefined) {
            marked.stopAsked = true;
            if (marked.child !== undefined)
                marked.child.stopping = true;
        }
        await awaitWithContext(this.#enqueue(routed, () => (marked === undefined ? this.#stop(routed) : this.#stopMarked(routed, marked))), context);
    }
    async retry(address, _context) {
        const routed = this.#addresses.get(address.key);
        if (routed !== undefined) {
            routed.failure = undefined;
            this.#state.refresh();
            this.#forget(routed);
        }
        this.route.retry(address);
    }
    step(name) {
        return { name, kinds: [this.#options.kind], reload: (_built, context) => this.#rollout(context) };
    }
    async close(context) {
        if (!this.#closing.signal.aborted)
            this.#closing.abort(closed());
        clearInterval(this.#idleTimer);
        this.#idleTimer = undefined;
        // Each stop, then what its exit queued (the clear of a killed child's lock file).
        const stops = [...this.#addresses.values()].map((routed) => this.#enqueue(routed, () => this.#stop(routed)).then(() => routed.queue));
        // The base's files stay until every child exited or was killed (a stopping worker's closers may import a lazy
        // chunk), also when `context` ends the wait first: nothing forks once closing, and only files this component
        // wrote go. The kit releases the data directory's lock only after this close resolved.
        const exited = Promise.all(stops).then(() => {
            if (this.#base?.kind === "built")
                this.#base.base.remove();
        });
        await awaitWithContext(exited, context);
    }
    /** `context`'s abort closes the component (the route's is aborted when the host closes). */
    #closeWith(context) {
        const signal = context.abortSignal;
        if (signal === undefined || signal.aborted)
            return;
        signal.addEventListener("abort", () => void this.close(BACKGROUND_CONTEXT).catch(() => { }), { once: true });
    }
    /** The record of `address`, made by its first use. */
    #routed(address) {
        let routed = this.#addresses.get(address.key);
        if (routed === undefined) {
            routed = {
                address,
                queue: Promise.resolve(),
                turns: Promise.resolve(),
                pending: 0,
                child: undefined,
                failure: undefined,
                starting: undefined,
                recovering: undefined,
                recovered: undefined,
            };
            this.#addresses.set(address.key, routed);
        }
        return routed;
    }
    /** Runs `operation` after the address's earlier ones. */
    #enqueue(routed, operation) {
        routed.pending++;
        const run = routed.queue.then(operation);
        routed.queue = run.then(() => this.#done(routed), () => this.#done(routed));
        return run;
    }
    /** An operation ended. */
    #done(routed) {
        routed.pending--;
        this.#forget(routed);
    }
    /** A start settled: no longer starting. */
    #settled(routed, starting) {
        if (routed.starting === starting)
            routed.starting = undefined;
    }
    /** Forgets an address with no operation, no child and no failure. */
    #forget(routed) {
        if (routed.pending === 0 && routed.child === undefined && routed.failure === undefined) {
            this.#addresses.delete(routed.address.key);
        }
    }
    /**
     * A start: after the previous child's exit and the worker base's build, the app's start data, the fork, the start
     * message with its set, then `started`, all within one start timer (decision "One start timer covers the app's
     * start hook"). Its failure fails the address; `close` ends it at any of its waits (an app's `start` that ignores
     * its signal too), a forked child is stopped.
     */
    async #start(routed, starting, routing) {
        const { address } = routed;
        // After the previous child's exit was published (its link closes before, which may have asked for this start):
        // a crash recorded meanwhile rejects this start.
        await routed.child?.gone.promise;
        const crashed = routed.failure;
        if (crashed !== undefined)
            throw uncrossed(crashed.error);
        if (this.#closing.signal.aborted)
            throw closed();
        // The kind's worker base: a start waits for its build, and fails while it failed.
        const base = await awaitWithContext(this.#built(), this.#closingContext).catch(() => {
            // `#built` never rejects: the close ended the wait.
            throw closed();
        });
        if (this.#closing.signal.aborted)
            throw closed();
        if (base.kind === "failed")
            throw this.#fail(routed, { error: base.error, public: START_FAILED }, undefined);
        // The start's own work from here, under one signal: the close or the start timer ends whichever wait it is in (the
        // app's start hook, the set's read, the lock's clear, `started`), and the start fails with the timer's error.
        const expired = new AbortController();
        const timer = setTimeout(() => expired.abort(new Error(`worker ${address.key}: did not start within ${START_TIMEOUT / 1000} s`)), START_TIMEOUT);
        const signal = AbortSignal.any([this.#closing.signal, expired.signal]);
        try {
            const data = await this.#startData(routed, routing, signal);
            // Checked in the same synchronous step as the fork, which writes the base's files (`file()`): never after the
            // close (the kit releases the data directory's lock after it; a later start owns `baseDir` then).
            if (this.#closing.signal.aborted)
                throw closed();
            let child;
            try {
                child = this.#fork(routed, starting, base.base);
            }
            catch (error) {
                throw this.#fail(routed, { error, public: START_FAILED }, undefined);
            }
            return await this.#connect(routed, starting, child, data, routing, signal);
        }
        finally {
            clearTimeout(timer);
        }
    }
    /**
     * The app's start data for `routed`'s worker, ended by `signal` (the close, or the start timer, whose error fails the
     * start).
     */
    async #startData(routed, routing, signal) {
        try {
            const data = Promise.resolve(this.#options.start(routed.address, withAbortSignal(signal, routing)));
            return await awaitWithContext(data, withAbortSignal(signal, BACKGROUND_CONTEXT));
        }
        catch (error) {
            if (this.#closing.signal.aborted)
                throw closed();
            throw this.#fail(routed, { error, public: START_FAILED }, undefined);
        }
    }
    /**
     * The forked `child`'s start: its set (the recovering rollout's, else the newest), the lock's clear, the start
     * message, then `started`. Every app hook in here throws privately (`worker_failed`); holders and `state` get the
     * fixed public message (Astra's recheck R3: `principal` threw through to a guest).
     */
    async #connect(routed, starting, child, data, routing, signal) {
        const { address } = routed;
        const context = withAbortSignal(signal, routing);
        try {
            const scripts = starting.scripts ?? (await this.#options.plugins.scripts(this.#options.kind, context));
            child.runs = { kind: "starting", start: startSetOf(scripts) };
            const lock = this.#options.lock(address);
            // A worker killed without its exit hooks (SIGKILL), maybe by an earlier server, left its socket file, which fails
            // its successors closed. The component is the one clearer of its addresses' locks, in the address's queue: one
            // clear at a time (decision "Stale lock files are cleared by the starter"). A live holder (an old worker still
            // exiting) is kept and waited for.
            await clearStaleLock(lock, context);
            child.lock = lock;
            child.process.send({ kind: "start", address, start: data, scripts, lock });
            await awaitWithContext(child.started.promise, withAbortSignal(signal, BACKGROUND_CONTEXT));
            return {
                link: child.process.link,
                principal: this.#options.principal(address),
                trusted: true,
                opened: (incarnation) => this.#opened(routed, child, incarnation),
                // The route did not take the link: the stop queued behind this start stops its child.
                refused: () => {
                    starting.refused = true;
                },
            };
        }
        catch (error) {
            // Closing is a stop (no failure); anything else fails the start.
            if (this.#closing.signal.aborted)
                child.stopping = true;
            else
                child.cause ??= { error, public: START_FAILED, killed: true };
            child.process.kill();
            await child.gone.promise;
            if (this.#closing.signal.aborted)
                throw closed();
            throw uncrossed(routed.failure?.error ?? START_FAILED);
        }
    }
    /** Forks the address's worker and records its events on it as they happen. */
    #fork(routed, starting, base) {
        const { address } = routed;
        const onOutput = this.#options.onOutput;
        let child;
        const process = new WorkerProcess({
            entry: base.file(),
            // No `--enable-source-maps`: Node would parse the base's whole map at the first stack made text (Chord makes a
            // kept error's stack text at once), a p2 session worker's about 1M positions, 50 MiB of its heap for its
            // life. Stacks name the bundle's files and functions; its source maps lie beside them (an app passes the
            // flag in `execArgv` to have Node map them, at that cost).
            execArgv: this.#options.execArgv ?? [],
            ...(this.#environment === undefined ? {} : { env: this.#environment }),
            ...(onOutput === undefined ? {} : { onOutput: (stream, chunk) => onOutput(address, stream, chunk) }),
        }, {
            control: (message) => this.#control(routed, child, message),
            linkLost: () => this.#linkLost(child),
            linkClosed: () => this.#linkClosed(child),
            exited: (exit) => this.#exited(routed, child, exit),
        });
        child = {
            process,
            status: "starting",
            // A stop asked while its start ran (before this fork): the child's end is that stop.
            stopping: starting.stopAsked,
            cause: undefined,
            started: Promise.withResolvers(),
            ready: Promise.withResolvers(),
            gone: Promise.withResolvers(),
            incarnation: undefined,
            idleSince: undefined,
            idleStop: false,
            runs: READING,
            reloaded: undefined,
            ended: undefined,
            grace: undefined,
            lock: undefined,
        };
        // Nobody may wait for them.
        child.started.promise.catch(() => { });
        child.ready.promise.catch(() => { });
        starting.child = child;
        routed.child = child;
        this.#state.refresh();
        this.#watchIdle();
        return child;
    }
    /**
     * `child`'s link completed its handshake with its host's `incarnation`: in `state` before anything else that host
     * sent is handled, so a handler of its first call finds its `ctx.incarnation` there.
     */
    #opened(routed, child, incarnation) {
        child.incarnation = incarnation;
        if (routed.child === child)
            this.#state.refresh();
    }
    /** A control message of `child`. */
    #control(routed, child, message) {
        switch (message.kind) {
            case "started":
                child.started.resolve();
                return;
            case "ready":
                child.status = "running";
                child.idleSince = message.idle ? Date.now() : undefined;
                child.runs = { kind: "said", runs: message.runs };
                child.ready.resolve(message.report);
                if (routed.child === child)
                    this.#state.refresh();
                return;
            case "idle":
                child.idleSince = message.idle ? (child.idleSince ?? Date.now()) : undefined;
                return;
            case "fatal":
                // Redacted by the child's `redact`: public as it is.
                child.cause ??= { error: uncrossed(message.error), public: message.error };
                child.started.reject(uncrossed(message.error));
                child.process.kill();
                return;
            case "reloaded":
            case "reload_failed":
                child.runs = { kind: "said", runs: message.runs };
                child.reloaded?.(message);
        }
    }
    /** This side closed `child`'s link (the heartbeat, a protocol error): its child is stopped, its exit a lost link. */
    #linkLost(child) {
        this.#ended(child);
        if (child.stopping)
            return;
        child.cause ??= lostLink(child);
        this.#shutdown(child);
        this.#state.refresh();
    }
    /**
     * The child's side closed its link (it is exiting, or it closed its IPC and lives on): its reloads end; one that does
     * not exit within the grace is killed, its exit a lost link unless a stop was asked by then (read when the grace
     * ends: a stop asked after the close is that stop too). A stop's own grace stays; a stop asked during its start has
     * sent no `shutdown` yet and armed none.
     */
    #linkClosed(child) {
        this.#ended(child);
        if (child.grace !== undefined)
            return;
        child.grace = setTimeout(() => {
            if (!child.stopping)
                child.cause ??= lostLink(child);
            child.process.kill();
        }, GRACE);
    }
    /**
     * `child` exited, its link closed before this was told (`WorkerProcess`): what it sent and was not handled yet is
     * dropped and the calls it made are aborted, so a transaction of theirs not yet at its commit is refused. Its
     * waiters end now; its exit is published (`#left`) once the commits queued in the server's store before now
     * settled (the only changes of its calls that can still land: a queued commit ignores its caller's abort). Until
     * then `state` still shows it, and its address's next start waits (`gone`).
     */
    #exited(routed, child, exit) {
        clearTimeout(child.grace);
        // Read now: what its events recorded up to its exit.
        const clean = child.stopping && child.cause === undefined;
        const cause = child.cause ?? { error: exitError(routed.address, exit, child) };
        const shown = cause.public ?? publicExit(exit, child);
        const failure = clean ? undefined : { ...cause, public: shown };
        child.started.reject(uncrossed(shown));
        child.ready.reject(uncrossed(shown));
        this.#ended(child);
        const lock = child.lock;
        // A child a signal ended (SIGKILL) ran no exit hooks: its socket file would stay until the address's next start.
        // Cleared in the queue, like a start's clear; a failure here is the next start's to report (it clears again).
        if (lock !== undefined && exit.signal !== null) {
            void this.#enqueue(routed, () => clearStaleLock(lock, BACKGROUND_CONTEXT)).catch(() => { });
        }
        // `settled` never rejects.
        void (this.#store?.settled() ?? Promise.resolve()).then(() => {
            this.#left(routed, child, exit, failure);
            child.gone.resolve();
        });
    }
    /**
     * Publishes `child`'s exit: a stop's exit (no `failure`) forgets it, as does a lost link the address recovers from
     * (`worker_link_lost`: its holders' route resolves again, a start after this); any other is a crash that fails the
     * address (`worker_exited` and `worker_failed` once, the full error and stderr tail for the app's logs only), except
     * once the component closes.
     */
    #left(routed, child, exit, failure) {
        if (routed.child !== child)
            return;
        routed.child = undefined;
        if (failure !== undefined && !this.#closing.signal.aborted) {
            if (failure.lost === true && this.#recovers(routed)) {
                this.#options.onError({ kind: "worker_link_lost", address: routed.address.key, error: failure.error });
            }
            else {
                const { code, signal } = exit;
                // A failed start's kill is the component's own act (Opus's second recheck): only `worker_failed`.
                if (failure.killed !== true) {
                    this.#options.onError({ kind: "worker_exited", address: routed.address.key, code, signal });
                }
                this.#fail(routed, failure, child.process.stderrTail);
            }
        }
        this.#state.refresh();
        this.#forget(routed);
    }
    /**
     * Whether `routed` recovers from its running child's lost link, recorded when it does: not within a minute of the
     * last recovery, so a worker that loses every link fails instead of restarting in a loop.
     */
    #recovers(routed) {
        const now = Date.now();
        if (routed.recovered !== undefined && now - routed.recovered < RECOVERY_WINDOW)
            return false;
        routed.recovered = now;
        return true;
    }
    /**
     * `child`'s link is gone or it exited (the first of these): its outstanding reload and every one queued behind it
     * settle, `stopped` when a stop asked for it, else failed.
     */
    #ended(child) {
        if (child.ended !== undefined)
            return;
        child.ended =
            child.stopping && child.cause === undefined
                ? { kind: "stopped" }
                : { kind: "failed", error: new ChordError({ code: "unavailable", message: "worker: its link is gone" }) };
        child.reloaded?.({ kind: "reload_failed", error: { message: "worker: its link is gone" } });
    }
    /**
     * Fails `routed` with `cause` (`worker_failed` once, with the full error and `stderrTail`); returns the public error
     * a start rejects with.
     */
    #fail(routed, cause, stderrTail) {
        routed.failure = { error: cause.public, at: Date.now() };
        this.#options.onError({
            kind: "worker_failed",
            address: routed.address.key,
            error: cause.error,
            ...(stderrTail === undefined ? {} : { stderrTail }),
        });
        this.#state.refresh();
        return uncrossed(cause.public);
    }
    /**
     * A stop whose suspension marked `starting`, at its turn (after the start settled and the route answered it). A
     * refused link: the stop. Otherwise the route took the link because the suspension was lifted for a start (a
     * `retry`, the last holder's release followed by a new hold), or the start ended before its link (nothing is left
     * to stop): the stop is dropped and the mark cleared, so the child's later end counts as what it is (D120, D131).
     */
    async #stopMarked(routed, starting) {
        if (starting.refused) {
            await this.#stop(routed);
            return;
        }
        // The start settled: only its child still reads the mark.
        if (starting.child !== undefined)
            starting.child.stopping = false;
    }
    /** A stop: `shutdown`, the grace, then the tree killed; resolves once its exit was published. */
    async #stop(routed) {
        const child = routed.child;
        if (child === undefined)
            return;
        child.stopping = true;
        this.#shutdown(child);
        this.#state.refresh();
        await child.gone.promise;
    }
    /** Asks `child` to shut down and kills its tree after the grace. */
    #shutdown(child) {
        child.status = "stopping";
        child.process.send({ kind: "shutdown" });
        clearTimeout(child.grace);
        child.grace = setTimeout(() => child.process.kill(), GRACE);
    }
    /** Starts the idle check (every second) while any worker exists. */
    #watchIdle() {
        if (this.#idleTimer !== undefined)
            return;
        this.#idleTimer = setInterval(() => this.#checkIdle(), IDLE_CHECK);
        this.#idleTimer.unref();
    }
    /** Queues a stop for every worker idle since `idleMs()`; stops checking once no worker is left. */
    #checkIdle() {
        const idleMs = this.#idleMs();
        const now = Date.now();
        let workers = 0;
        for (const routed of this.#addresses.values()) {
            const child = routed.child;
            if (child === undefined)
                continue;
            workers++;
            if (child.idleStop || child.status !== "running")
                continue;
            if (child.idleSince === undefined || now - child.idleSince < idleMs)
                continue;
            child.idleStop = true;
            void this.#enqueue(routed, () => this.#idleStop(routed, child));
        }
        if (workers === 0) {
            clearInterval(this.#idleTimer);
            this.#idleTimer = undefined;
        }
    }
    /** An idle stop when it runs: only if `child` is still the address's and still idle (a hold may have come since). */
    async #idleStop(routed, child) {
        child.idleStop = false;
        if (routed.child !== child || child.idleSince === undefined)
            return;
        if (Date.now() - child.idleSince < this.#idleMs())
            return;
        await this.#stop(routed);
    }
    /** How long a worker idles before it is stopped. */
    #idleMs() {
        return this.#options.idleMs?.() ?? IDLE_MS;
    }
    /**
     * The rollout step (§4): the set as this rollout applied it, read now (before another rollout changes it); the
     * failures recorded before it cleared and the held ones recovered (`RouteHandle.recover`: a stopped address stays
     * suspended; listed once ready or failed, its start loading this rollout's set), a failure whose start still unwinds
     * once that start settled; the set shipped, in parallel, to every other worker that does not run it, decided at its
     * address's turn, reserved now (listed only when shipped). `context`'s abort ends only this wait: the entries still
     * waiting are listed with its error.
     */
    async #rollout(context) {
        const { kind, plugins } = this.#options;
        const scripts = plugins.current(kind) ?? (await plugins.scripts(kind, context));
        const entries = [];
        const recovered = new Set();
        for (const routed of [...this.#addresses.values()]) {
            if (routed.failure === undefined)
                continue;
            recovered.add(routed);
            const host = routed.address.key;
            // A failure with a start in flight is that start's (a failed address starts nothing else: a new hold's resolve
            // throws at once, D176): it still unwinds, and the route ignores a recovery until it settled the rejection.
            const failing = routed.starting;
            const entry = failing === undefined ? this.#recover(routed, scripts) : this.#recoverAfter(routed, failing, scripts);
            if (entry !== undefined)
                entries.push({ host, entry });
        }
        for (const routed of this.#addresses.values()) {
            if (recovered.has(routed))
                continue;
            const target = targetOf(routed);
            if (target === undefined)
                continue;
            entries.push({ host: routed.address.key, entry: this.#turn(routed, target, scripts) });
        }
        const hosts = await Promise.all(entries.map(({ host, entry }) => bounded(host, entry, context)));
        return { hosts: hosts.filter((host) => host !== undefined) };
    }
    /**
     * Clears `routed`'s failure and recovers it: the start the route resolves in this call loads `scripts` (D150), and
     * its entry is that start's load; nothing when nobody holds it (the address goes).
     */
    #recover(routed, scripts) {
        routed.failure = undefined;
        this.#state.refresh();
        routed.recovering = scripts;
        this.route.recover(routed.address);
        routed.recovering = undefined;
        const starting = routed.starting;
        if (starting !== undefined)
            return this.#retried(routed, starting.started);
        this.#forget(routed);
        return undefined;
    }
    /**
     * `#recover` once `failing`, the start whose failure `routed` records, settled; a turn of its own when another
     * rollout recovered it meanwhile. The callbacks are registered on `started` after the route's own wait for it (its
     * resolve's `await` of the very promise `resolve` returned: `createWorkers` passes it through unwrapped): the route
     * settles the rejection in that reaction, with no await before it, so they run once its `recover` resolves again (a
     * test pins it).
     */
    #recoverAfter(routed, failing, scripts) {
        const settled = () => {
            if (routed.failure !== undefined)
                return this.#recover(routed, scripts);
            const target = targetOf(routed);
            return target === undefined ? undefined : this.#turn(routed, target, scripts);
        };
        return failing.started.then(settled, settled);
    }
    /** A retried address's entry: its start's load report once ready, or its error. */
    async #retried(routed, started) {
        const host = routed.address.key;
        try {
            await started;
            const child = routed.child;
            if (child === undefined)
                throw new Error("worker: exited");
            return { kind: "reloaded", host, report: uncrossedReport(await child.ready.promise) };
        }
        catch (error) {
            return { kind: "failed", host, error };
        }
    }
    /** Reserves `routed`'s next turn for `target`, where `#decide` ships `scripts` or not. */
    #turn(routed, target, scripts) {
        const turn = routed.turns.then(() => this.#decide(routed.address.key, target, scripts));
        routed.turns = turn.then(() => { }, () => { });
        return turn;
    }
    /**
     * At its turn: nothing when the child runs `scripts` already, else ships them and settles on `reloaded`, its link's
     * loss or its exit. A recovered start is waited for until it started (its child then decides), a child that has
     * not recorded its start's set until `started` (the read may hold an older set), both within the start timer (D151).
     * Decided from what the child runs (`ChildRuns`): from `ready` on what it said, so a set it runs only in part (a
     * plugin that failed at a reload, or at its start) ships again, and a failed build ships every time; before `ready`
     * its start message's set (digests, failed builds), never waiting for `ready` (D144), so an unchanged set ships
     * nothing, a failed build of it too.
     */
    async #decide(host, target, scripts) {
        let child;
        if (target.kind === "start") {
            try {
                await target.starting.started;
            }
            catch (error) {
                return { kind: "failed", host, error };
            }
            // A start resolves only after its fork, which set `child`.
            child = target.starting.child;
        }
        else
            child = target.child;
        if (child.runs.kind === "reading") {
            try {
                // The start message, sent once its set is recorded, comes before `started`.
                await child.started.promise;
            }
            catch (error) {
                if (child.ended === undefined)
                    return { kind: "failed", host, error };
            }
        }
        if (child.ended !== undefined)
            return endedEntry(host, child.ended);
        if (runsSet(child.runs, scripts))
            return undefined;
        return this.#ship(host, child, scripts);
    }
    /** Ships `scripts` to `child`: settles on `reloaded`, `reload_failed`, its link's loss or its exit. */
    #ship(host, child, scripts) {
        return new Promise((resolve) => {
            child.reloaded = (reply) => {
                child.reloaded = undefined;
                if (reply.kind === "reloaded") {
                    resolve({ kind: "reloaded", host, report: uncrossedReport(reply.report) });
                }
                else if (child.ended !== undefined) {
                    resolve(endedEntry(host, child.ended));
                }
                else {
                    resolve({ kind: "failed", host, error: uncrossed(reply.error) });
                }
            };
            child.process.send({ kind: "reload", scripts });
        });
    }
}
/**
 * What a rollout reserves a turn for at `routed`: its child unless it is stopping; before a fork, only a start a
 * rollout recovered (it loads that rollout's set); any other start before its fork reads the newest set when it forks,
 * which has this rollout's.
 */
function targetOf(routed) {
    const { child, starting } = routed;
    if (child !== undefined)
        return child.status === "stopping" ? undefined : { kind: "child", child };
    return starting?.scripts === undefined ? undefined : { kind: "start", starting };
}
/** The entry of a turn whose child is gone: stopped cleanly, or failed. */
function endedEntry(host, ended) {
    return ended.kind === "stopped" ? { kind: "stopped", host } : { kind: "failed", host, error: ended.error };
}
/** What new starts reject with once the component closes. */
function closed() {
    return new ChordError({ code: "released", reason: "closed", message: "workers: closed" });
}
/** The public error of a running worker's lost link that fails its address (a second one within the window). */
const LINK_LOST = { message: "worker lost its link", code: "unavailable" };
/**
 * The cause of `child`'s lost link (the heartbeat, a protocol error, its own close of its link) while it lives: after
 * `ready`, one its address may recover from; before it, a failed start, its public error taken now (a shutdown that
 * follows makes it `stopping`, whose exit would read as the shutdown's own).
 */
function lostLink(child) {
    const error = new Error("worker: link lost");
    return child.status === "running" ? { error, public: LINK_LOST, lost: true } : { error, public: START_FAILED };
}
/** The full error of an exit nobody asked for (the app's logs). */
function exitError(address, { code, signal }, child) {
    const how = signal === null ? `code ${code}` : `signal ${signal}`;
    const when = child.status === "starting" ? "exited before it was ready" : "exited";
    return new ChordError({ code: "unavailable", message: `worker ${address.key}: ${when} (${how})` });
}
/** The public error of an exit: a start that failed, or the exit's code or signal. */
function publicExit({ code, signal }, child) {
    if (child.status === "starting")
        return START_FAILED;
    return { message: `worker exited (${signal ?? `code ${code}`})`, code: "unavailable" };
}
/**
 * Whether a child that runs `runs` runs exactly `scripts`; a child still reading its set runs nothing (unreachable from
 * `#decide`, which waits for its `started` first).
 */
function runsSet(runs, scripts) {
    if (runs.kind === "said")
        return runsAll(runs.runs, scripts);
    return runs.kind === "starting" && sameStart(runs.start, scripts);
}
/**
 * `entry` (`undefined`: nothing shipped), or `host` listed with the abort's error once `context` aborts first (the entry
 * goes on).
 */
async function bounded(host, entry, context) {
    try {
        return await awaitWithContext(entry, context);
    }
    catch (error) {
        return { kind: "failed", host, error };
    }
}
/** The workers' state: a JSON watchable of every address's `WorkerState`, published once per microtask turn. */
class WorkersState extends Source {
    #addresses;
    #value;
    #scheduled = false;
    constructor(addresses, batch) {
        super(batch);
        this.#addresses = addresses;
    }
    get value() {
        this.#value ??= stateOf(this.#addresses);
        // Plain JSON: statuses, numbers and crossed errors.
        return this.#value;
    }
    deliver(context) {
        const value = this.value;
        this.publish(value, [["r", value]], false, context);
    }
    /** Something changed: published with the turn's other changes while someone watches or derives from it. */
    refresh() {
        this.#value = undefined;
        if (this.#scheduled || (!this.watched && this.dependents.size === 0))
            return;
        this.#scheduled = true;
        queueMicrotask(() => {
            this.#scheduled = false;
            this.batch.within(() => this.changed(), BACKGROUND_CONTEXT);
        });
    }
}
/** Every address's state: its child's, or its failure; none for an address with neither. */
function stateOf(addresses) {
    const state = {};
    for (const [key, { child, failure }] of addresses) {
        if (failure !== undefined) {
            state[key] = { status: "failed", ...failure };
        }
        else if (child !== undefined) {
            const { pid, startedAt } = child.process;
            const { status, incarnation } = child;
            state[key] = { status, pid, startedAt, ...(incarnation === undefined ? {} : { incarnation }) };
        }
    }
    return state;
}
//# sourceMappingURL=workers.js.map