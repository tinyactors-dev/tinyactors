/**
 * An SCXML session: a faithful implementation of the algorithm in
 * W3C SCXML 1.0, Appendix D, plus executable content (§4), the data model
 * rules (§5), `<send>` / `<invoke>` (§6) and the SCXML Event I/O Processor
 * (Appendix C.1).
 *
 * Procedure names follow the spec so the two can be read side by side.
 * Performance is a non-goal: sets are rebuilt freely, nothing is cached.
 *
 * Scheduling: the internal queue is drained synchronously (a macrostep).
 * External events are processed one at a time on `clock.defer`, so the
 * session is always idle between external events and never re-entered.
 */
import { bind as bindDeclarative, connect as connectEvents, } from "./bridge.js";
import { realClock } from "./clock.js";
import { ElementBridge } from "./element-events.js";
import { nameMatch, parseDelay, SCXML_INVOKE_TYPES, SCXML_IOPROCESSOR } from "./events.js";
import { compile, documentOrder, exitOrder, isAtomic, isCompound, isCompoundOrRoot, isDescendant, properAncestors, SCXMLParseError, scxmlChildren, } from "./model.js";
import { ChildSessionEvent, DoneEvent, InvokeEvent, LogEvent, MacrostepEvent, MicrostepEvent, SCXMLErrorEvent, SendEvent, } from "./session-events.js";
import { DOMParser as BuiltinDOMParser } from "./xml/index.js";
// ──────────────────────────────── registry ────────────────────────────────
/** Sessions by id, for `#_scxml_<sessionid>` targets. */
const sessions = new Map();
let sessionCounter = 0;
/** Marks events that came from an invoked child (for finalize and cancellation filtering). */
const FROM_CHILD = Symbol("fromChild");
/**
 * SCXML text, an `<scxml>` element or a compiled model → a compiled model.
 * @internal used by the entry points' `createSession`
 */
export function resolveModel(source, opts = {}) {
    if (typeof source === "string")
        return compile(parseSCXML(source, opts.domParser), { loader: opts.loader });
    if ("root" in source && "states" in source)
        return source;
    return compile(source, { loader: opts.loader });
}
/**
 * Parse SCXML text into its `<scxml>` element.
 *
 * Uses `domParser` when given, else the environment's `DOMParser` (browsers
 * have one), else the library's own XML parser (Node, Bun and Deno have
 * none). A `domParser` must implement XML namespaces (happy-dom's does;
 * linkedom's doesn't, so it can't read SCXML).
 *
 * @throws {SCXMLParseError} `code: "SCXML_PARSE"` when the text isn't
 *   well-formed XML or the parser doesn't implement XML namespaces.
 */
export function parseSCXML(source, domParser) {
    const parser = domParser ?? defaultDOMParser();
    const doc = parser.parseFromString(source, "application/xml");
    const err = doc.getElementsByTagName("parsererror")[0];
    if (err || !doc.documentElement)
        throw new SCXMLParseError("SCXML_PARSE", `SCXML is not well-formed XML${err ? `: ${err.textContent?.trim()}` : ""}`);
    const root = doc.documentElement;
    const declared = root.getAttribute("xmlns");
    // a parser without XML namespaces (linkedom) reads every element as XHTML
    if (declared && root.namespaceURI !== declared)
        throw new SCXMLParseError("SCXML_PARSE", `The DOMParser ignores XML namespaces: <${root.localName} xmlns="${declared}"> came back in ${root.namespaceURI ?? "no namespace"}. ` +
            "SCXML needs a standards-compliant XML parser, such as happy-dom's.");
    return root;
}
/** The environment's `DOMParser`, else the library's own. */
function defaultDOMParser() {
    return typeof DOMParser !== "undefined" ? new DOMParser() : new BuiltinDOMParser();
}
// ──────────────────────────────── session ─────────────────────────────────
/**
 * A running (or not yet started) SCXML session.
 *
 * This is the type every session has, whichever data model runs it — use it
 * to type code that works with any session (renderers, tests, invoked
 * children). To create sessions, use `createSession` or `Session` from
 * `@tinyactors/scxmljs` (sandboxed) or `@tinyactors/scxmljs/trusted`.
 *
 * Lifetime: `start()` runs the chart; it ends by reaching a top-level final
 * state or by `cancel()`. Every session holds resources until `dispose()` —
 * a data model context (a QuickJS context, or an iframe / vm realm), timers,
 * listeners it installed with `connect()` / `bind()`, and an entry in a
 * page-wide registry used to route `<send target="#_scxml_<sessionid>">`
 * between sessions. Call `dispose()` when you are done with a session, even
 * a finished one.
 */
export class SCXMLSession extends EventTarget {
    /** The compiled chart the session runs. */
    model;
    /** The session's id: `_sessionid`, and the address `#_scxml_<sessionId>`. */
    sessionId;
    /** The session's data model (advanced: evaluate expressions against the running chart, for example in tools). */
    datamodel;
    opts;
    /** The clock this session schedules on (delayed sends, deferred event processing). */
    clock;
    configurationSet = new Set();
    statesToInvoke = new Set();
    internalQueue = [];
    externalQueue = [];
    historyValue = new Map();
    lateBound = new Set();
    invoked = new Map();
    invokeIds = new Map();
    delayed = new Map(); // send key → timer
    delayedBySendid = new Map();
    processors = new Map();
    ioSessions = new Map();
    parent;
    bridge;
    running = false;
    started = false;
    exited = false;
    busy = false;
    scheduled = false;
    sendCounter = 0;
    settleWaiters = [];
    resolveDone;
    /**
     * Resolves when the session terminates, with the top-level final state's
     * `<donedata>` (or `undefined`). It never rejects: a session that is
     * cancelled or disposed first resolves with `undefined` — check
     * `session.cancelled` to tell the two apart.
     */
    done = new Promise((resolve) => (this.resolveDone = resolve));
    constructor(model, opts = {}) {
        super();
        this.model = model;
        this.opts = opts;
        this.clock = opts.clock ?? realClock;
        if (opts.elementEvents || opts.reflect)
            this.bridge = new ElementBridge(this, model, this.clock, !!opts.elementEvents, opts.reflect === true ? {} : opts.reflect || false);
        this.sessionId = opts.sessionId ?? `session${++sessionCounter}.${Math.random().toString(36).slice(2, 8)}`;
        const ioprocessors = {
            [SCXML_IOPROCESSOR]: { location: `#_scxml_${this.sessionId}` },
            scxml: { location: `#_scxml_${this.sessionId}` },
        };
        for (const p of opts.ioprocessors ?? []) {
            const io = {
                sessionId: this.sessionId,
                deliver: (name, data, origin) => this.enqueueExternal({ name, type: "external", data, origin, origintype: p.type }),
            };
            this.ioSessions.set(p, io);
            for (const key of [p.type, ...(p.aliases ?? [])]) {
                this.processors.set(key, p);
                ioprocessors[key] = { location: p.location(io) };
            }
        }
        if (!opts.datamodel)
            throw new Error("no data model: use SCXMLSession/createSession from '@tinyactors/scxmljs' or '@tinyactors/scxmljs/trusted'");
        this.datamodel = opts.datamodel({
            sessionId: this.sessionId,
            name: model.name,
            ioprocessors,
            In: (id) => {
                const s = this.model.byId.get(id);
                return !!s && this.configurationSet.has(s);
            },
            timeoutMs: opts.scriptTimeoutMs,
            memoryLimitBytes: opts.memoryLimitBytes,
        });
    }
    // ───────────────────────────── typed listeners ─────────────────────────────
    /**
     * Listeners are wrapped so an exception in host code is reported and
     * swallowed: it can never abort a step (in Bun an uncaught listener error
     * would otherwise terminate the process).
     */
    wrapped = new WeakMap();
    addEventListener(type, listener, options) {
        if (!listener)
            return;
        const key = `${type}\0${capture(options)}`;
        let byKey = this.wrapped.get(listener);
        if (!byKey) {
            byKey = new Map();
            this.wrapped.set(listener, byKey);
        }
        let safe = byKey.get(key);
        if (!safe) {
            safe = (ev) => {
                try {
                    if (typeof listener === "function")
                        listener.call(this, ev);
                    else
                        listener.handleEvent(ev);
                }
                catch (e) {
                    console.error(`scxml: a "${type}" listener threw`, e);
                }
            };
            byKey.set(key, safe);
        }
        super.addEventListener(type, safe, options);
    }
    removeEventListener(type, listener, options) {
        if (!listener)
            return;
        const safe = this.wrapped.get(listener)?.get(`${type}\0${capture(options)}`);
        if (safe)
            super.removeEventListener(type, safe, options);
    }
    // ─────────────────────────────── public API ───────────────────────────────
    /** Active states, document order. */
    get configuration() {
        return [...this.configurationSet].sort(documentOrder);
    }
    /** The ids of the active states, document order. */
    activeStateIds() {
        return this.configuration.map((s) => s.id);
    }
    /**
     * Whether the state with this id is active.
     *
     * @throws {RangeError} when the chart has no state with this id.
     */
    isActive(id) {
        return this.configurationSet.has(this.stateById(id));
    }
    stateById(id) {
        const s = this.model.byId.get(id);
        if (!s)
            throw new RangeError(`no state "${id}" in ${this.model.name ? `chart "${this.model.name}"` : "the chart"}`);
        return s;
    }
    /** Whether this state node is active. */
    isActiveNode(s) {
        return this.configurationSet.has(s);
    }
    /** Active invocations: what `<invoke>` started and is still running, with the child session for SCXML invokes. */
    get invocations() {
        return [...this.invoked.values()].map((a) => ({ invokeid: a.id, type: a.type, state: a.node.state, node: a.node, session: a.child }));
    }
    /** The invoking session and invokeid, when this session was started by `<invoke>`. */
    get parentSession() {
        return this.parent;
    }
    /** `"idle"` before `start()`, `"running"`, or `"done"` once the session has terminated (see `cancelled` for how). */
    get status() {
        return this.exited ? "done" : this.started ? "running" : "idle";
    }
    /** The handle an I/O processor uses for this session. */
    ioSession(p) {
        return this.ioSessions.get(p);
    }
    /**
     * A plain-data copy of every variable declared with `<data>`, keyed by id.
     *
     * Values are copied out of the data model the way JSON would copy them:
     * objects and arrays are copied, functions are dropped, dates become ISO
     * strings, and properties whose value is `undefined` may be omitted. XML
     * values are serialised strings with the sandboxed data model and DOM nodes
     * with the trusted one. Variables created by `<script>` without `<data>`
     * are not included. After `dispose()` it returns `{}`.
     */
    snapshot() {
        if (this.exited && !this.running && this.disposedDm)
            return {};
        return this.datamodel.snapshot(this.model.allData.map((d) => d.getAttribute("id")));
    }
    /**
     * Enqueue an external event. Events sent before `start()` wait in the queue
     * and are processed, in order, once the session starts; events sent after
     * it has terminated are dropped.
     */
    send(name, data) {
        this.enqueueExternal({ name, type: "external", data });
    }
    /** `interpret()` — spec Appendix D. */
    start() {
        if (this.started)
            return this;
        if (this.disposedDm)
            throw new Error(`session ${this.sessionId} was disposed before it started: create a new session`);
        this.started = true;
        this.running = true;
        sessions.set(this.sessionId, this);
        for (const [p, io] of this.ioSessions)
            p.attach?.(io);
        this.busy = true;
        try {
            this.initializeDatamodel();
            for (const s of this.model.scripts)
                this.executeContent([s]);
            this.bridge?.start();
            const entered = this.enterStates([this.model.root.initial]);
            this.afterMicrostep([this.model.root.initial], [], entered, undefined);
            this.mainEventLoop();
        }
        finally {
            this.busy = false;
        }
        this.emit(new MacrostepEvent(this, { configuration: this.configuration }));
        this.schedule();
        this.checkSettled();
        return this;
    }
    /**
     * Cancel the session from outside (like a parent cancelling an invoke):
     * it exits all states, running `onexit` handlers, without a done event.
     */
    cancel() {
        if (!this.started || this.exited)
            return;
        this.running = false;
        this.wasCancelled = true;
        if (!this.busy)
            this.exitInterpreter();
        this.bridge?.cleanup();
    }
    /**
     * Release everything the session holds: cancels it if it is still running
     * (running `onexit` handlers, no done event), stops its timers, removes
     * listeners installed by `connect()` / `bind()` and attributes set by
     * `reflect`, frees the data model context and leaves the session registry.
     * `done` resolves (with `undefined` if it hadn't finished). Safe to call
     * more than once; the session can't be used afterwards (`start()` throws).
     */
    dispose() {
        // never started: it ends here, cancelled, without having run
        if (!this.started)
            this.exited = this.wasCancelled = true;
        this.cancel();
        this.bridge?.cleanup();
        this.lifetime.abort();
        this.disposedDm = true;
        this.datamodel.dispose();
        // a session disposed before it ever started never ran exitInterpreter
        this.resolveDone(undefined);
        this.checkSettled();
    }
    /** True when the session was ended by `cancel()` / `dispose()` rather than by reaching a final state. */
    get cancelled() {
        return this.wasCancelled;
    }
    wasCancelled = false;
    disposedDm = false;
    lifetime = new AbortController();
    /**
     * Aborts when the session terminates (final state, cancel) or is disposed.
     * Pass it to `addEventListener(…, { signal })` to tie host listeners to the session.
     */
    get signal() {
        return this.lifetime.signal;
    }
    /**
     * Send `scxmlEvent` whenever `target` fires `domType` (space-separated types or an array).
     * `scxmlEvent` may be a function of the DOM event (null/undefined: don't send);
     * `data` computes the event data. Returns a disposer; also disconnects on
     * `options.signal` abort and when the session terminates.
     */
    connect(target, domType, scxmlEvent, data, options) {
        return connectEvents(this, target, domType, scxmlEvent, data, options);
    }
    /**
     * Declarative sends by event delegation on `root`: elements with
     * `data-scxml-send` (see `bind` in bridge.ts for the attribute rules).
     * Returns a disposer; also disconnects on `options.signal` abort and when
     * the session terminates.
     */
    bind(root, options) {
        return bindDeclarative(this, root, options);
    }
    // ───────────────────────────── promise helpers ─────────────────────────────
    /**
     * Resolves once the session is idle: both queues are empty and no
     * processing is scheduled (or the session has terminated / not started).
     * Pending delayed `<send>`s and replies still owed by I/O processors or
     * invoked services do not count — the session is idle while it waits for them.
     *
     * It is driven by the session's own scheduler, never by polling: with a
     * `VirtualClock`, nothing happens until the host calls `clock.run()`, and
     * the promise resolves during that call.
     */
    settled() {
        if (this.isIdle())
            return Promise.resolve();
        return new Promise((resolve) => this.settleWaiters.push(resolve));
    }
    /**
     * Resolves with the configuration at the first moment `what` holds:
     * immediately, after a macrostep, or on entering a top-level final state
     * (the configuration is cleared right after that, per the spec).
     *
     * `what`: a state id (active), several ids (all active) or a predicate.
     * Rejects with a `RangeError` at once when an id names no state of the
     * chart, with `options.signal.reason` on abort, a `TimeoutError`
     * DOMException after `timeoutMs` (measured on the session's clock), or an
     * Error when the session terminates first.
     */
    waitFor(what, options = {}) {
        if (typeof what !== "function")
            try {
                for (const id of typeof what === "string" ? [what] : what)
                    this.stateById(id);
            }
            catch (e) {
                return Promise.reject(e);
            }
        const test = typeof what === "function" ? what : (s) => (typeof what === "string" ? [what] : what).every((id) => s.isActive(id));
        const describe = typeof what === "function" ? "the condition" : `[${typeof what === "string" ? what : what.join(", ")}]`;
        const { signal, timeoutMs } = options;
        return new Promise((resolve, reject) => {
            if (signal?.aborted)
                return reject(signal.reason);
            let timer;
            const cleanup = () => {
                this.removeEventListener("macrostep", onMacrostep);
                this.removeEventListener("microstep", onMicrostep);
                this.signal.removeEventListener("abort", onTerminated);
                signal?.removeEventListener("abort", onAbort);
                if (timer !== undefined)
                    this.clock.clearTimeout(timer);
            };
            const check = () => {
                let ok;
                try {
                    ok = test(this);
                }
                catch (e) {
                    cleanup();
                    reject(e);
                    return true;
                }
                if (ok) {
                    cleanup();
                    resolve(this.configuration);
                }
                return ok;
            };
            const onMacrostep = () => void check();
            // the only moment a top-level final state is observable
            const onMicrostep = (e) => {
                if (e.entered.some((s) => s.kind === "final" && s.parent === this.model.root))
                    check();
            };
            const onTerminated = () => {
                cleanup();
                reject(new Error(`session ${this.sessionId} terminated before ${describe} held`));
            };
            const onAbort = () => {
                cleanup();
                reject(signal.reason);
            };
            if (check())
                return;
            if (this.signal.aborted)
                return onTerminated();
            this.addEventListener("macrostep", onMacrostep);
            this.addEventListener("microstep", onMicrostep);
            this.signal.addEventListener("abort", onTerminated, { once: true });
            signal?.addEventListener("abort", onAbort, { once: true });
            if (timeoutMs != null)
                timer = this.clock.setTimeout(() => {
                    timer = undefined;
                    cleanup();
                    reject(new DOMException(`timed out after ${timeoutMs}ms waiting for ${describe}`, "TimeoutError"));
                }, timeoutMs);
        });
    }
    /**
     * An async iterator over macrosteps, ending when the session terminates
     * (or `options.signal` aborts). Macrosteps are buffered, so none are lost
     * while the consumer is busy.
     *
     *     for await (const step of session.steps()) render(step.configuration);
     */
    steps(options = {}) {
        const buffer = [];
        let wake;
        let ended = false;
        const onMacrostep = (e) => {
            buffer.push(e);
            wake?.();
        };
        const end = () => {
            if (ended)
                return;
            ended = true;
            this.removeEventListener("macrostep", onMacrostep);
            this.signal.removeEventListener("abort", end);
            options.signal?.removeEventListener("abort", end);
            wake?.();
        };
        this.addEventListener("macrostep", onMacrostep);
        this.signal.addEventListener("abort", end, { once: true });
        options.signal?.addEventListener("abort", end, { once: true });
        if (this.signal.aborted || options.signal?.aborted)
            end();
        const iterator = {
            [Symbol.asyncIterator]: () => iterator,
            next: async () => {
                while (!buffer.length && !ended)
                    await new Promise((r) => (wake = r));
                wake = undefined;
                const value = buffer.shift();
                return value ? { value, done: false } : { value: undefined, done: true };
            },
            return: async () => {
                end();
                buffer.length = 0;
                return { value: undefined, done: true };
            },
        };
        return iterator;
    }
    isIdle() {
        return (!this.started ||
            this.exited ||
            this.disposedDm ||
            (!this.busy && !this.scheduled && !this.externalQueue.length && !this.internalQueue.length));
    }
    checkSettled() {
        if (this.settleWaiters.length && this.isIdle())
            for (const resolve of this.settleWaiters.splice(0))
                resolve();
    }
    // ──────────────────────────── event loop (App. D) ─────────────────────────
    /**
     * The part of `mainEventLoop` that runs until the session has to wait for
     * an external event: macrosteps, then invokes, repeated while invoking
     * produced internal events.
     */
    mainEventLoop() {
        const limit = this.opts.maxMicrosteps ?? 100_000;
        let steps = 0;
        while (this.running) {
            let macrostepDone = false;
            while (this.running && !macrostepDone) {
                let trigger;
                let enabled = this.selectEventlessTransitions();
                if (enabled.length === 0) {
                    trigger = this.internalQueue.shift();
                    if (!trigger)
                        macrostepDone = true;
                    else {
                        this.datamodel.setEvent(trigger);
                        enabled = this.selectTransitions(trigger);
                    }
                }
                if (enabled.length) {
                    this.microstep(enabled, trigger);
                    if (++steps > limit) {
                        this.emitError("error.platform", `more than ${limit} microsteps in one macrostep: stopping`);
                        this.running = false;
                    }
                }
            }
            if (!this.running)
                break;
            for (const state of [...this.statesToInvoke].sort(documentOrder))
                for (const inv of [...state.invokes].sort(documentOrder))
                    this.invoke(inv);
            this.statesToInvoke.clear();
            if (this.internalQueue.length)
                continue;
            break;
        }
        if (!this.running)
            this.exitInterpreter();
    }
    /** Process one external event: the second half of `mainEventLoop`. */
    processExternalEvent() {
        const ev = this.externalQueue.shift();
        if (!ev)
            return;
        this.datamodel.setEvent(ev);
        for (const state of this.configuration) {
            for (const inv of state.invokes) {
                const active = this.invoked.get(this.invokeIds.get(inv) ?? "");
                if (!active)
                    continue;
                if (ev[FROM_CHILD] && ev.invokeid === active.id)
                    this.applyFinalize(inv);
                if (inv.autoforward)
                    this.deliverToInvoke(active, stripMarks(ev)); // every external event (§6.4.1)
            }
        }
        const enabled = this.selectTransitions(ev);
        if (enabled.length)
            this.microstep(enabled, ev);
        this.mainEventLoop();
        this.emit(new MacrostepEvent(this, { event: stripMarks(ev), configuration: this.configuration }));
    }
    schedule() {
        if (this.scheduled || this.exited)
            return;
        if (!this.externalQueue.length && !this.internalQueue.length)
            return;
        this.scheduled = true;
        this.clock.defer(() => this.pump());
    }
    pump() {
        this.scheduled = false;
        if (!this.running || this.busy)
            return;
        this.busy = true;
        try {
            if (this.internalQueue.length) {
                // internal events that arrived asynchronously (delayed #_internal sends, late errors)
                this.mainEventLoop();
                this.emit(new MacrostepEvent(this, { configuration: this.configuration }));
            }
            else
                this.processExternalEvent();
        }
        finally {
            this.busy = false;
        }
        if (!this.running && !this.exited)
            this.exitInterpreter();
        this.schedule();
        this.checkSettled();
    }
    enqueueExternal(ev) {
        // before start() events wait in the queue; once the session has ended they are dropped
        if (this.exited || this.disposedDm || (this.started && !this.running))
            return;
        this.externalQueue.push(ev);
        if (this.started)
            this.schedule();
    }
    enqueueInternal(ev) {
        this.internalQueue.push(ev);
        if (!this.busy)
            this.schedule();
    }
    /** `exitInterpreter()` */
    exitInterpreter() {
        if (this.exited)
            return;
        this.exited = true;
        this.running = false;
        let doneData;
        let reachedFinal = false;
        for (const s of [...this.configurationSet].sort(exitOrder)) {
            for (const block of s.onexit)
                this.executeContent(scxmlChildren(block, this.model.ns));
            for (const inv of s.invokes)
                this.cancelInvoke(inv);
            this.configurationSet.delete(s);
            if (s.kind === "final" && s.parent === this.model.root) {
                reachedFinal = true;
                doneData = this.evaluateDoneData(s);
            }
        }
        for (const t of this.delayed.values())
            this.clock.clearTimeout(t);
        this.delayed.clear();
        for (const [p, io] of this.ioSessions)
            p.detach?.(io);
        sessions.delete(this.sessionId);
        if (reachedFinal && !this.wasCancelled)
            this.returnDoneEvent(doneData);
        this.emit(new DoneEvent(this, { data: doneData }));
        this.bridge?.done(doneData);
        this.lifetime.abort();
        this.resolveDone(doneData);
        this.checkSettled();
    }
    returnDoneEvent(data) {
        const p = this.parent;
        if (p)
            p.session.receiveFromChild(p.invokeid, { name: `done.invoke.${p.invokeid}`, type: "external", data });
    }
    // ──────────────────────────── selection (App. D) ──────────────────────────
    selectEventlessTransitions() {
        return this.select(null);
    }
    selectTransitions(ev) {
        return this.select(ev);
    }
    select(ev) {
        const enabled = [];
        const atomic = [...this.configurationSet].filter(isAtomic).sort(documentOrder);
        for (const state of atomic) {
            loop: for (const s of [state, ...properAncestors(state, null)]) {
                for (const t of [...s.transitions].sort(documentOrder)) {
                    const eventOk = ev ? t.events.length > 0 && nameMatch(t.events, ev.name) : t.events.length === 0;
                    if (eventOk && this.conditionMatch(t)) {
                        if (!enabled.includes(t))
                            enabled.push(t);
                        break loop;
                    }
                }
            }
        }
        return this.removeConflictingTransitions(enabled);
    }
    conditionMatch(t) {
        return t.cond == null ? true : this.evaluateCondition(t.cond, t.element);
    }
    removeConflictingTransitions(enabled) {
        let filtered = [];
        for (const t1 of enabled) {
            let t1Preempted = false;
            const toRemove = new Set();
            const exit1 = this.computeExitSet([t1]);
            for (const t2 of filtered) {
                const exit2 = this.computeExitSet([t2]);
                if ([...exit1].some((s) => exit2.has(s))) {
                    if (isDescendant(t1.source, t2.source))
                        toRemove.add(t2);
                    else {
                        t1Preempted = true;
                        break;
                    }
                }
            }
            if (!t1Preempted) {
                filtered = filtered.filter((t) => !toRemove.has(t));
                filtered.push(t1);
            }
        }
        return filtered;
    }
    // ───────────────────────────── microstep (App. D) ─────────────────────────
    microstep(enabled, event) {
        const exited = this.exitStates(enabled);
        this.executeTransitionContent(enabled);
        const entered = this.enterStates(enabled);
        this.afterMicrostep(enabled, exited, entered, event && stripMarks(event));
    }
    /** The configuration is consistent again: tell the host (session event, then element events / attributes). */
    afterMicrostep(transitions, exited, entered, event) {
        this.emit(new MicrostepEvent(this, { event, transitions, exited, entered }));
        this.bridge?.microstep(transitions, exited, entered, event);
    }
    exitStates(enabled) {
        const statesToExit = [...this.computeExitSet(enabled)];
        for (const s of statesToExit)
            this.statesToInvoke.delete(s);
        statesToExit.sort(exitOrder);
        for (const s of statesToExit)
            for (const h of s.history)
                this.historyValue.set(h, [...this.configurationSet].filter((s0) => (h.historyType === "deep" ? isAtomic(s0) && isDescendant(s0, s) : s0.parent === s)));
        for (const s of statesToExit) {
            for (const block of [...s.onexit])
                this.executeContent(scxmlChildren(block, this.model.ns));
            for (const inv of s.invokes)
                this.cancelInvoke(inv);
            this.configurationSet.delete(s);
        }
        return statesToExit;
    }
    computeExitSet(transitions) {
        const statesToExit = new Set();
        for (const t of transitions) {
            if (!t.targets.length)
                continue;
            const domain = this.getTransitionDomain(t);
            if (!domain)
                continue;
            for (const s of this.configurationSet)
                if (isDescendant(s, domain))
                    statesToExit.add(s);
        }
        return statesToExit;
    }
    executeTransitionContent(enabled) {
        for (const t of enabled)
            if (t.element)
                this.executeContent(scxmlChildren(t.element, this.model.ns));
    }
    enterStates(enabled) {
        const statesToEnter = new Set();
        const statesForDefaultEntry = new Set();
        const defaultHistoryContent = new Map();
        this.computeEntrySet(enabled, statesToEnter, statesForDefaultEntry, defaultHistoryContent);
        const entered = [...statesToEnter].sort(documentOrder);
        for (const s of entered) {
            this.configurationSet.add(s);
            this.statesToInvoke.add(s);
            if (this.model.binding === "late" && !this.lateBound.has(s)) {
                this.lateBound.add(s);
                this.bindData(s.data);
            }
            for (const block of s.onentry)
                this.executeContent(scxmlChildren(block, this.model.ns));
            if (statesForDefaultEntry.has(s) && s.initial?.element)
                this.executeContent(scxmlChildren(s.initial.element, this.model.ns));
            const hc = defaultHistoryContent.get(s);
            if (hc)
                this.executeContent(scxmlChildren(hc, this.model.ns));
            if (s.kind === "final") {
                const parent = s.parent;
                if (parent === this.model.root)
                    this.running = false;
                else {
                    this.internalQueue.push({ name: `done.state.${parent.id}`, type: "platform", data: this.evaluateDoneData(s) });
                    const grandparent = parent.parent;
                    if (grandparent?.kind === "parallel" && grandparent.children.every((c) => this.isInFinalState(c)))
                        this.internalQueue.push({ name: `done.state.${grandparent.id}`, type: "platform" });
                }
            }
        }
        return entered;
    }
    computeEntrySet(transitions, statesToEnter, statesForDefaultEntry, defaultHistoryContent) {
        for (const t of transitions) {
            for (const s of t.targets)
                this.addDescendantStatesToEnter(s, statesToEnter, statesForDefaultEntry, defaultHistoryContent);
            const ancestor = this.getTransitionDomain(t);
            for (const s of this.getEffectiveTargetStates(t))
                this.addAncestorStatesToEnter(s, ancestor, statesToEnter, statesForDefaultEntry, defaultHistoryContent);
        }
    }
    addDescendantStatesToEnter(state, statesToEnter, statesForDefaultEntry, defaultHistoryContent) {
        if (state.kind === "history") {
            const hv = this.historyValue.get(state);
            let targets;
            if (hv)
                targets = hv;
            else {
                const t = state.transitions[0];
                if (t.element)
                    defaultHistoryContent.set(state.parent, t.element);
                targets = t.targets;
            }
            for (const s of targets)
                this.addDescendantStatesToEnter(s, statesToEnter, statesForDefaultEntry, defaultHistoryContent);
            for (const s of targets)
                this.addAncestorStatesToEnter(s, state.parent, statesToEnter, statesForDefaultEntry, defaultHistoryContent);
            return;
        }
        statesToEnter.add(state);
        if (isCompound(state)) {
            statesForDefaultEntry.add(state);
            for (const s of state.initial.targets)
                this.addDescendantStatesToEnter(s, statesToEnter, statesForDefaultEntry, defaultHistoryContent);
            for (const s of state.initial.targets)
                this.addAncestorStatesToEnter(s, state, statesToEnter, statesForDefaultEntry, defaultHistoryContent);
        }
        else if (state.kind === "parallel") {
            for (const child of state.children)
                if (![...statesToEnter].some((s) => isDescendant(s, child)))
                    this.addDescendantStatesToEnter(child, statesToEnter, statesForDefaultEntry, defaultHistoryContent);
        }
    }
    addAncestorStatesToEnter(state, ancestor, statesToEnter, statesForDefaultEntry, defaultHistoryContent) {
        for (const anc of properAncestors(state, ancestor)) {
            if (anc.kind === "scxml")
                continue;
            statesToEnter.add(anc);
            if (anc.kind === "parallel")
                for (const child of anc.children)
                    if (![...statesToEnter].some((s) => isDescendant(s, child)))
                        this.addDescendantStatesToEnter(child, statesToEnter, statesForDefaultEntry, defaultHistoryContent);
        }
    }
    isInFinalState(s) {
        if (isCompound(s))
            return s.children.some((c) => c.kind === "final" && this.configurationSet.has(c));
        if (s.kind === "parallel")
            return s.children.every((c) => this.isInFinalState(c));
        return false;
    }
    getTransitionDomain(t) {
        const tstates = this.getEffectiveTargetStates(t);
        if (!tstates.length)
            return null;
        if (t.type === "internal" && isCompound(t.source) && tstates.every((s) => isDescendant(s, t.source)))
            return t.source;
        return this.findLCCA([t.source, ...tstates]);
    }
    findLCCA(stateList) {
        const [head, ...tail] = stateList;
        for (const anc of properAncestors(head, null).filter(isCompoundOrRoot))
            if (tail.every((s) => isDescendant(s, anc)))
                return anc;
        return this.model.root;
    }
    getEffectiveTargetStates(t) {
        const targets = new Set();
        for (const s of t.targets) {
            if (s.kind === "history") {
                const hv = this.historyValue.get(s);
                for (const x of hv ?? this.getEffectiveTargetStates(s.transitions[0]))
                    targets.add(x);
            }
            else
                targets.add(s);
        }
        return [...targets];
    }
    // ───────────────────────────── data model (§5) ────────────────────────────
    initializeDatamodel() {
        if (this.model.binding === "early")
            this.bindData(this.model.allData);
        else {
            // late: every variable exists from the start, values are assigned on first entry
            for (const d of this.model.allData)
                this.declare(d.getAttribute("id"), undefined);
            this.lateBound.add(this.model.root);
            this.bindData(this.model.root.data);
        }
    }
    bindData(data) {
        for (const d of data) {
            const id = d.getAttribute("id");
            if (this.opts.data && id in this.opts.data) {
                this.declare(id, this.opts.data[id]);
                continue;
            }
            try {
                const expr = d.getAttribute("expr");
                if (expr != null)
                    this.datamodel.declareExpr(id, expr);
                else if (d.hasAttribute("src")) {
                    const text = this.model.resources.get(d);
                    if (text == null || text instanceof Error)
                        throw new Error(`could not load <data src="${d.getAttribute("src")}">: ${text?.message ?? "no loader"}`);
                    this.datamodel.declareValue(id, this.parseTextValue(text));
                }
                else
                    this.datamodel.declareValue(id, this.inlineValue(d));
            }
            catch (e) {
                this.declare(id, undefined);
                this.raiseExecutionError(e, d);
            }
        }
    }
    declare(id, value) {
        try {
            this.datamodel.declareValue(id, value);
        }
        catch (e) {
            this.raiseExecutionError(e, null);
        }
    }
    /** Inline content of `<data>`, `<content>`, `<assign>` (spec §5.3, B.2): JSON, else a space-normalised string. */
    inlineValue(el) {
        const elements = scxmlChildrenAny(el);
        if (elements.length)
            return elements.length === 1 ? elements[0] : elements;
        const text = el.textContent ?? "";
        if (!text.trim())
            return undefined;
        return this.parseTextValue(text);
    }
    /** Text content: JSON if it parses, XML if it is a document, else a whitespace-normalised string (spec B.2). */
    parseTextValue(text) {
        const t = text.trim();
        try {
            return JSON.parse(t);
        }
        catch {
            /* not JSON */
        }
        if (t.startsWith("<")) {
            try {
                return parseSCXMLLike(t, this.opts.domParser);
            }
            catch {
                /* not XML either */
            }
        }
        return t.replace(/\s+/g, " ");
    }
    evaluateCondition(cond, element) {
        try {
            return this.datamodel.condition(cond);
        }
        catch (e) {
            this.raiseExecutionError(e, element);
            return false;
        }
    }
    evaluateDoneData(finalState) {
        const dd = finalState.donedata;
        if (!dd)
            return undefined;
        try {
            return this.evaluatePayload(dd);
        }
        catch (e) {
            this.raiseExecutionError(e, dd);
            return undefined;
        }
    }
    /** namelist / `<param>` / `<content>` → event data. */
    evaluatePayload(el) {
        const kids = scxmlChildren(el, this.model.ns);
        const content = kids.find((c) => c.localName === "content");
        if (content) {
            const expr = content.getAttribute("expr");
            return expr != null ? this.datamodel.evaluate(expr) : this.inlineValue(content);
        }
        const params = kids.filter((c) => c.localName === "param");
        const namelist = (el.getAttribute("namelist") ?? "").split(/\s+/).filter(Boolean);
        if (!params.length && !namelist.length)
            return undefined;
        // every key/value pair is kept, even duplicates (spec §5.7): a repeated name collects its values in an array
        const out = {};
        const repeated = new Set();
        const add = (name, value) => {
            if (!Object.hasOwn(out, name))
                out[name] = value;
            else if (repeated.has(name))
                out[name].push(value);
            else {
                out[name] = [out[name], value];
                repeated.add(name);
            }
        };
        for (const name of namelist) {
            if (!this.datamodel.isValidLocation(name))
                throw new Error(`namelist: "${name}" is not a valid location`);
            add(name, this.datamodel.evaluate(name));
        }
        for (const p of params) {
            const name = p.getAttribute("name");
            const expr = p.getAttribute("expr");
            const location = p.getAttribute("location");
            if (location != null && !this.datamodel.isValidLocation(location))
                throw new Error(`<param name="${name}">: "${location}" is not a valid location`);
            add(name, this.datamodel.evaluate(expr ?? location ?? "undefined"));
        }
        return out;
    }
    // ────────────────────────── executable content (§4) ───────────────────────
    /** Execute a block. An error raises `error.execution` and ends the block (spec §4.9). */
    executeContent(actions) {
        try {
            for (const a of actions)
                this.execute(a);
        }
        catch (e) {
            this.raiseExecutionError(e, e instanceof ActionError ? e.element : null, e instanceof ActionError ? e.sendid : undefined);
        }
    }
    execute(a) {
        const attr = (n) => a.getAttribute(n);
        const fail = (e) => {
            throw e instanceof ActionError ? e : new ActionError(message(e), a);
        };
        try {
            switch (a.localName) {
                case "raise":
                    this.internalQueue.push({ name: attr("event"), type: "internal" });
                    break;
                case "log":
                    this.emit(new LogEvent(this, {
                        label: attr("label") ?? "",
                        // an empty expr (`<log label="…" expr=""/>`, as W3C test 307 writes) logs no value
                        value: (attr("expr") ?? "").trim() ? this.datamodel.evaluate(attr("expr")) : undefined,
                    }));
                    break;
                case "assign": {
                    const location = attr("location");
                    const expr = attr("expr");
                    if (expr != null)
                        this.datamodel.assignExpr(location, expr);
                    else
                        this.datamodel.assignValue(location, this.inlineValue(a));
                    break;
                }
                case "script": {
                    const src = attr("src");
                    const code = src != null ? this.model.resources.get(a) : (a.textContent ?? "");
                    if (code instanceof Error || code == null)
                        throw new Error(`script src "${src}" is unavailable`);
                    this.datamodel.script(code);
                    break;
                }
                case "if": {
                    // conditions that fail to evaluate count as false (§5.9.1) — the block goes on
                    let branchTaken = this.evaluateCondition(attr("cond"), a);
                    let executing = branchTaken;
                    for (const c of scxmlChildren(a, this.model.ns)) {
                        if (c.localName === "elseif") {
                            executing = !branchTaken && this.evaluateCondition(c.getAttribute("cond"), c);
                            branchTaken ||= executing;
                        }
                        else if (c.localName === "else") {
                            executing = !branchTaken;
                            branchTaken = true;
                        }
                        else if (executing)
                            this.execute(c);
                    }
                    break;
                }
                case "foreach":
                    this.datamodel.foreach(attr("array"), attr("item"), attr("index"), () => {
                        for (const c of scxmlChildren(a, this.model.ns))
                            this.execute(c);
                    });
                    break;
                case "send":
                    this.executeSend(a);
                    break;
                case "cancel": {
                    const sendid = attr("sendid") ?? String(this.datamodel.evaluate(attr("sendidexpr")));
                    for (const key of this.delayedBySendid.get(sendid) ?? []) {
                        this.clock.clearTimeout(this.delayed.get(key));
                        this.delayed.delete(key);
                    }
                    this.delayedBySendid.delete(sendid);
                    break;
                }
                default:
                    break;
            }
        }
        catch (e) {
            fail(e);
        }
    }
    // ───────────────────────────── <send> (§6.2) ─────────────────────────────
    executeSend(a) {
        const attr = (n) => a.getAttribute(n);
        const evalAttr = (name, exprName) => {
            if (a.hasAttribute(name))
                return attr(name);
            if (a.hasAttribute(exprName))
                return String(this.datamodel.evaluate(attr(exprName)));
            return undefined;
        };
        // all arguments are evaluated when <send> executes (§6.2.3)
        const event = evalAttr("event", "eventexpr");
        const target = evalAttr("target", "targetexpr") ?? "";
        const type = evalAttr("type", "typeexpr") ?? SCXML_IOPROCESSOR;
        let sendid = attr("id") ?? undefined;
        if (a.hasAttribute("idlocation")) {
            sendid = `${this.sessionId}.send${++this.sendCounter}`;
            this.datamodel.assignValue(attr("idlocation"), sendid);
        }
        try {
            this.prepareAndSend(a, event, target, type, sendid);
        }
        catch (e) {
            throw new ActionError(message(e), a, sendid);
        }
    }
    prepareAndSend(a, event, target, type, sendid) {
        const attr = (n) => a.getAttribute(n);
        const evalAttr = (name, exprName) => {
            if (a.hasAttribute(name))
                return attr(name);
            if (a.hasAttribute(exprName))
                return String(this.datamodel.evaluate(attr(exprName)));
            return undefined;
        };
        const delayValue = evalAttr("delay", "delayexpr");
        const delay = delayValue == null ? 0 : parseDelay(delayValue);
        if (Number.isNaN(delay))
            throw new Error(`<send>: invalid delay "${delayValue}"`);
        const data = this.evaluatePayload(a);
        const scxmlType = type === SCXML_IOPROCESSOR || type === "scxml";
        const processor = scxmlType ? undefined : this.processors.get(type);
        if (!scxmlType && !processor)
            throw new Error(`<send>: unsupported type "${type}"`);
        if (scxmlType && event == null)
            throw new Error(`<send>: the SCXML processor needs an event name`);
        if (scxmlType && !isValidScxmlTarget(target))
            throw new Error(`<send>: invalid target "${target}"`);
        if (delay > 0 && target === "#_internal")
            throw new Error(`<send>: cannot delay an event to #_internal`);
        const dispatch = () => {
            this.emit(new SendEvent(this, { message: { event: event ?? "", target, type: processor?.type ?? SCXML_IOPROCESSOR, data, sendid } }));
            if (processor) {
                try {
                    processor.send({ event: event ?? "", target, type: processor.type, data, sendid }, this.ioSessions.get(processor));
                }
                catch (e) {
                    this.communicationError(sendid, e);
                }
            }
            else
                this.dispatchScxml(event, target, data, sendid);
        };
        if (delay > 0) {
            const key = sendid ?? `${this.sessionId}.anon${++this.sendCounter}`;
            const timer = this.clock.setTimeout(() => {
                this.delayed.delete(key);
                this.delayedBySendid.get(key)?.delete(key);
                if (this.running)
                    dispatch();
            }, delay);
            this.delayed.set(key, timer);
            if (sendid) {
                const keys = this.delayedBySendid.get(sendid) ?? new Set();
                keys.add(key);
                this.delayedBySendid.set(sendid, keys);
            }
        }
        else
            dispatch();
    }
    /** The SCXML Event I/O Processor (Appendix C.1). */
    dispatchScxml(name, target, data, sendid) {
        const ev = {
            name,
            type: "external",
            sendid,
            origin: `#_scxml_${this.sessionId}`,
            origintype: SCXML_IOPROCESSOR,
            data,
        };
        if (target === "")
            return this.enqueueExternal(ev);
        if (target === "#_internal")
            return this.enqueueInternal({ ...ev, type: "internal" });
        if (target === "#_parent") {
            if (!this.parent)
                return this.communicationError(sendid, "no parent session");
            return this.parent.session.receiveFromChild(this.parent.invokeid, ev);
        }
        if (target.startsWith("#_scxml_")) {
            const other = sessions.get(target.slice("#_scxml_".length));
            if (!other || other.status === "done")
                return this.communicationError(sendid, `no session "${target}"`);
            return other.enqueueExternal(ev);
        }
        const active = this.invoked.get(target.slice(2));
        if (!active)
            return this.communicationError(sendid, `no invoked session "${target}"`);
        this.deliverToInvoke(active, ev);
    }
    communicationError(sendid, e) {
        this.emitError("error.communication", message(e));
        this.enqueueInternal({ name: "error.communication", type: "platform", sendid });
    }
    // ───────────────────────────── <invoke> (§6.4) ────────────────────────────
    invoke(inv) {
        const el = inv.element;
        const attr = (n) => el.getAttribute(n);
        let id;
        let ctx;
        try {
            const type = attr("type") ?? (el.hasAttribute("typeexpr") ? String(this.datamodel.evaluate(attr("typeexpr"))) : "scxml");
            const src = attr("src") ?? (el.hasAttribute("srcexpr") ? String(this.datamodel.evaluate(attr("srcexpr"))) : undefined);
            if (el.hasAttribute("id"))
                id = attr("id");
            else {
                id = `${inv.state.id}.${this.sessionId}.${++this.sendCounter}`;
                if (el.hasAttribute("idlocation"))
                    this.datamodel.assignValue(attr("idlocation"), id);
            }
            const params = (this.evaluatePayload(withoutContent(el, this.model.ns)) ?? {});
            const contentEl = scxmlChildren(el, this.model.ns).find((c) => c.localName === "content");
            let content;
            if (contentEl) {
                const expr = contentEl.getAttribute("expr");
                content = expr != null ? this.datamodel.evaluate(expr) : this.inlineValue(contentEl);
            }
            ctx = { invokeid: id, type, src, content, params };
        }
        catch (e) {
            this.raiseExecutionError(e, el);
            return;
        }
        const active = { id, node: inv, type: ctx.type, pending: [] };
        this.invoked.set(id, active);
        this.invokeIds.set(inv, id);
        this.emit(new InvokeEvent(this, { invokeid: id, invokeType: ctx.type, state: inv.state }));
        const full = {
            ...ctx,
            sendToParent: (name, data) => this.receiveFromChild(id, { name, type: "external", data }),
            done: (data) => this.receiveFromChild(id, { name: `done.invoke.${id}`, type: "external", data }),
        };
        const started = (service) => {
            if (this.invoked.get(id) !== active)
                return service.cancel(); // cancelled while starting
            active.service = service;
            // The invoked session starts now — at the end of the macrostep, as the spec's main loop does —
            // so it is already running (and has entered its states) when the next event could cancel it.
            service.start?.();
            // then the events sent to it while its source was still loading (a session that
            // hasn't started yet drops incoming events, so this must come after start)
            for (const ev of active.pending.splice(0))
                service.send(ev);
        };
        const failed = (e) => {
            if (this.invoked.get(id) !== active)
                return;
            this.invoked.delete(id);
            this.raiseExecutionError(e, el);
        };
        try {
            const r = SCXML_INVOKE_TYPES.has(ctx.type) ? this.invokeScxml(full) : this.customInvoke(full);
            if (r instanceof Promise)
                r.then(started, failed);
            else
                started(r);
        }
        catch (e) {
            failed(e);
        }
    }
    customInvoke(ctx) {
        const invoker = this.opts.invokers?.[ctx.type];
        if (!invoker)
            throw new Error(`<invoke>: unsupported type "${ctx.type}"`);
        return invoker(ctx);
    }
    /** SCXML child sessions. Synchronous unless the loader is asynchronous. */
    invokeScxml(ctx) {
        const make = (root) => {
            const m = compile(root, { loader: this.opts.loader });
            const spawn = (model) => {
                // children don't inherit elementEvents/reflect: their elements live inside the parent's <content>
                const child = new SCXMLSession(model, {
                    ...this.opts,
                    sessionId: undefined,
                    data: ctx.params,
                    elementEvents: false,
                    reflect: false,
                });
                child.parent = { session: this, invokeid: ctx.invokeid };
                const active = this.invoked.get(ctx.invokeid);
                if (active)
                    active.child = child;
                this.emit(new ChildSessionEvent(this, { invokeid: ctx.invokeid, child }));
                const service = {
                    send: (ev) => child.enqueueExternal({ ...ev }),
                    cancel: () => child.cancel(),
                    // started by the parent once the invocation is registered, so early replies find it
                    // (also when the child's source arrived asynchronously)
                    start: () => child.start(),
                };
                return service;
            };
            return m instanceof Promise ? m.then(spawn) : spawn(m);
        };
        if (ctx.content instanceof Object && isElement(ctx.content)) {
            const root = ctx.content.localName === "scxml" ? ctx.content : null;
            if (!root)
                throw new Error("<invoke>: inline <content> must contain an <scxml> document");
            return make(root);
        }
        if (typeof ctx.content === "string")
            return make(parseSCXML(ctx.content, this.opts.domParser));
        if (ctx.src != null) {
            if (!this.opts.loader)
                throw new Error(`<invoke>: no loader for src "${ctx.src}"`);
            const text = this.opts.loader(ctx.src);
            return typeof text === "string"
                ? make(parseSCXML(text, this.opts.domParser))
                : text.then((t) => make(parseSCXML(t, this.opts.domParser)));
        }
        throw new Error("<invoke>: needs src, srcexpr or <content>");
    }
    cancelInvoke(inv) {
        const id = this.invokeIds.get(inv);
        if (!id)
            return;
        this.invokeIds.delete(inv);
        const active = this.invoked.get(id);
        if (!active)
            return;
        this.invoked.delete(id);
        active.service?.cancel();
    }
    applyFinalize(inv) {
        if (inv.finalize)
            this.executeContent(scxmlChildren(inv.finalize, this.model.ns));
    }
    deliverToInvoke(active, ev) {
        if (active.service)
            active.service.send(ev);
        else
            active.pending.push(ev);
    }
    /** An event from an invoked child (or done.invoke): stamped with its invokeid. */
    receiveFromChild(invokeid, ev) {
        if (!this.invoked.has(invokeid))
            return; // cancelled
        this.enqueueExternal({ ...ev, invokeid, [FROM_CHILD]: true });
    }
    // ─────────────────────────────── errors ───────────────────────────────
    raiseExecutionError(e, element, sendid) {
        this.emitError("error.execution", message(e), element);
        this.internalQueue.push({ name: "error.execution", type: "platform", sendid, data: { message: message(e) } });
        if (!this.busy)
            this.schedule();
    }
    emitError(kind, msg, element = null) {
        this.emit(new SCXMLErrorEvent(this, { kind, message: msg, element }));
    }
    emit(event) {
        this.dispatchEvent(event);
    }
}
// ─────────────────────────────── helpers ───────────────────────────────
class ActionError extends Error {
    element;
    sendid;
    constructor(msg, element,
    /** set for errors raised by <send>, so the error event carries it (spec §5.10.1) */
    sendid) {
        super(msg);
        this.element = element;
        this.sendid = sendid;
    }
}
function capture(options) {
    return typeof options === "boolean" ? options : !!options?.capture;
}
function message(e) {
    return e instanceof Error ? e.message : String(e);
}
function stripMarks(ev) {
    const { [FROM_CHILD]: _, ...rest } = ev;
    return rest;
}
function isValidScxmlTarget(target) {
    return target === "" || target === "#_internal" || target === "#_parent" || /^#_scxml_.+/.test(target) || /^#_[^#].*/.test(target);
}
function isElement(v) {
    return typeof v === "object" && v !== null && v.nodeType === 1;
}
/** Element children of any namespace (inline XML content). */
function scxmlChildrenAny(el) {
    return Array.from(el.children);
}
/** Parse arbitrary XML text into a document element (throws when it isn't XML). */
function parseSCXMLLike(text, domParser) {
    const parser = domParser ?? defaultDOMParser();
    const doc = parser.parseFromString(text, "application/xml");
    if (doc.getElementsByTagName("parsererror").length)
        throw new Error("not XML");
    return doc.documentElement;
}
/** A shallow view of `<invoke>` without `<content>`, for namelist/param evaluation. */
function withoutContent(el, ns) {
    const clone = el.cloneNode(false);
    for (const c of scxmlChildren(el, ns))
        if (c.localName === "param")
            clone.appendChild(c.cloneNode(true));
    return clone;
}
//# sourceMappingURL=session.js.map