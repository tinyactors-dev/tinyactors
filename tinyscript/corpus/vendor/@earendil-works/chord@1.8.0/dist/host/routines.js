// Routines (§14): the standing behaviour an object or a facet declares, `self.on(source, fn)` and `self.onLive(fn)`.
// They start once their owner went live and stop when it ends (their ctx aborted, the drain waits for running calls);
// each call gets its own ctx and its own `chord.routine` root span; a call that throws is reported and called again
// after a backoff.
import { withTelemetry } from "../context/index.js";
import { PendingOps } from "../delta/index.js";
import { NativeSource, Source } from "../state/internal.js";
import { capped, ended, OpenSpan, untraced } from "../telemetry.js";
import { NativeWatch, } from "../watch.js";
import { nextDelay } from "./backoff.js";
import { CallContext } from "./ctx.js";
import { resolveWatchable } from "./reference.js";
import { sleep } from "./sleep.js";
const DONE = { kind: "done" };
/** What `#failing` says of a source failed now. */
const FAILING = { kind: "failed" };
/** One run of an `onLive` that lasted this long resets its backoff. */
const LONG_RUN = 60_000;
/** An owner's routines: declared while its factory (or setup) runs, started once when it went live. */
export class Routines {
    #declared = [];
    #ons = 0;
    #lives = 0;
    /** Declares `on(source, fn)`; whether the source is JSON or native is decided by its watch (`OnRoutine`). */
    on(source, fn) {
        this.#declared.push({ kind: "on", at: { kind: "on", position: ++this.#ons }, source, fn });
    }
    /** Whether nothing was declared. */
    get empty() {
        return this.#declared.length === 0;
    }
    /** Declares `onLive(fn)`. */
    onLive(fn) {
        this.#declared.push({ kind: "onLive", at: { kind: "onLive", position: ++this.#lives }, fn });
    }
    /**
     * Starts every routine for `owner`, which went live; they stop when its context is aborted. A routine whose
     * synchronous start ends the owner (an `onLive` releasing its last reference) starts none of the later ones.
     */
    start(owner) {
        for (const declaration of this.#declared) {
            if (owner.context.abortSignal?.aborted)
                return;
            if (declaration.kind === "on")
                void new OnRoutine(owner, declaration).start();
            else
                void live(owner, declaration);
        }
    }
}
/**
 * Runs `onLive`'s handler until it returns or its owner ends; a throw is reported and the handler restarts after the
 * backoff.
 */
async function live(owner, { at, fn }) {
    let delay;
    while (!owner.context.abortSignal?.aborted) {
        const started = Date.now();
        const end = await call(owner, at, fn, undefined);
        const { called } = end;
        if (called.kind === "done" || owner.context.abortSignal?.aborted) {
            callEnded(end, owner, undefined);
            return;
        }
        failed(owner, at, called.error);
        delay = nextDelay(Date.now() - started >= LONG_RUN ? undefined : delay);
        callEnded(end, owner, delay);
        try {
            await sleep(delay, owner.context);
        }
        catch {
            return;
        }
    }
}
/**
 * Runs one routine call under its own ctx (its `ctx.get` references released when it settles) in its `chord.routine`
 * root span, linked to `trigger` (the span of the commit that changed its source, when known), admitted to the owner's
 * drain before the handler runs: a handler may end its own owner before its first await. Resolves with how it ended and
 * its span, still open (`callEnded`); never rejects.
 */
function call(owner, at, invoke, trigger) {
    const { host, context } = owner;
    const span = untraced(host.telemetry)
        ? undefined
        : new OpenSpan(host.telemetry, "chord.routine", {
            "chord.host": host.spanHost,
            type: owner.type,
            object: capped(owner.label),
            routine: at.kind,
            position: at.position,
        });
    if (span !== undefined && trigger !== undefined && !untraced(trigger))
        span.span.addLink({ context: trigger });
    const ctx = new CallContext(span === undefined ? context : withTelemetry(span.span, context), owner.caller, host);
    const settled = Promise.withResolvers();
    owner.admit(settled.promise, () => ctx.settle());
    const finish = (called) => {
        ctx.settle();
        settled.resolve({ called, span });
    };
    // Plugin code: a synchronous throw becomes the rejection.
    (async () => invoke(ctx))().then(() => finish(DONE), (error) => finish({ kind: "failed", error }));
    return settled.promise;
}
/**
 * A routine call's span ends: `ok`, `aborted` (a cancel), or `error` with `routine_failed` and, when its routine calls
 * again after a backoff, a `chord.retry` event with that delay.
 */
function callEnded({ called, span }, owner, backoff) {
    if (span === undefined)
        return;
    if (called.kind === "done") {
        span.span.setAttributes({ outcome: "ok" });
    }
    else {
        const outcome = ended(span.span, "routine_failed", called.error, owner.context.abortSignal);
        if (outcome === "error" && backoff !== undefined)
            span.span.addEvent("chord.retry", { backoff });
        span.span.setAttributes({ outcome });
    }
    span.end();
}
/** Reports a failed routine call or source. */
function failed(owner, routine, error) {
    owner.host.report({ kind: "routine_failed", object: owner.label, routine, error });
}
/**
 * One `on` routine. Its watch's listener never throws (a throwing listener would end the watch) and never waits: it
 * keeps the newest frame, folding JSON ops, and the routine makes one call at a time from it, the first call and the
 * retries after a throw through the same pending frame.
 */
class OnRoutine {
    #owner;
    #declaration;
    #state = { kind: "starting" };
    /** A native source's watch yields values without ops; decided by its watch's class. */
    #native = false;
    /** The newest value no call got yet. */
    #pending;
    /** The ops of the frames since the last call (JSON sources), folded. */
    #ops = new PendingOps();
    /** One of the frames since the last call was a retirement (JSON sources). */
    #retired = false;
    #basis = "none";
    /** The value of the last call: a retry after a throw calls with it. */
    #last;
    /** The last call reported a retirement: a retry after a throw reports it again. */
    #lastRetired = false;
    #delay;
    /** The source failed after its last value: no call until its next value (a retry waits too). */
    #failed = false;
    /** The span of the commit that made the newest frame (a frame's context), linked from the next call's span. */
    #trigger;
    constructor(owner, declaration) {
        this.#owner = owner;
        this.#declaration = declaration;
    }
    /**
     * Takes the watch and calls with its value. On a failed Chord source it waits for its first good value instead (a
     * source that never had one is followed until it has). A source that cannot be watched otherwise is reported; an
     * owner or source that ended meanwhile ends the routine. Never rejects.
     */
    async start() {
        const { source, at } = this.#declaration;
        let failing = this.#failing();
        while (failing?.kind === "no_value") {
            if (!(await this.#firstValue(failing.source))) {
                this.#state = { kind: "ended" };
                return;
            }
            // Asked again: a failure may have followed the first value before this resumed (one receive turn).
            failing = this.#failing();
        }
        let watch;
        try {
            watch = await source.watch(this.#owner.context);
        }
        catch (error) {
            this.#state = { kind: "ended" };
            if (!this.#aborted())
                failed(this.#owner, at, error);
            return;
        }
        this.#native = watch instanceof NativeWatch;
        void watch.closed.then((end) => this.#end(end));
        try {
            // Both listeners return at once.
            watch.start((call, frame) => {
                if (call.kind === "value")
                    this.#frame(call, frame.telemetry);
                else
                    this.#failure();
                return Promise.resolve();
            });
        }
        catch {
            // The watch ended while it was taken (the owner or the source ended): `closed` says how.
            return;
        }
        // A watch opened on a failed source holds its last good value, a stale one: its first call is the failure.
        if (failing?.kind === "failed") {
            this.#state = { kind: "idle" };
            return;
        }
        this.#pending = { value: watch.value };
        this.#next();
    }
    /**
     * Whether the source is a Chord source failed now (`failed`), or a JSON one with no value yet (`no_value`, with the
     * source to follow); `undefined` otherwise (Durable's views tell their failures through their watches).
     */
    #failing() {
        const declared = this.#declaration.source;
        // A native source opens its watch at its last good value while failed (a registry whose `compose` threw): its
        // first call is the failure, not that stale value.
        if (declared instanceof NativeSource)
            return declared.start().kind === "failed" ? FAILING : undefined;
        let source;
        try {
            source = resolveWatchable(this.#declaration.source);
        }
        catch {
            // Not bound or ended: the watch says so.
            return undefined;
        }
        if (!(source instanceof Source))
            return undefined;
        let start;
        try {
            start = source.start();
        }
        catch {
            return undefined;
        }
        if (start.kind === "value")
            return undefined;
        return start.kind === "none" || start.last === undefined ? { kind: "no_value", source } : { kind: "failed" };
    }
    /**
     * Follows `source`, failed with no value, until its first good value (`true`), or until it or the owner ends
     * (`false`): a subscriber of its own, since a watch has nothing to start at.
     */
    #firstValue(source) {
        const signal = this.#owner.context.abortSignal;
        return new Promise((resolve) => {
            const done = (got) => {
                source.unsubscribe(subscriber);
                signal?.removeEventListener("abort", aborted);
                resolve(got);
            };
            const subscriber = {
                advance: (call) => {
                    if (call.kind === "value")
                        done(true);
                },
                end: () => done(false),
                endAfterDelivery: () => done(false),
            };
            const aborted = () => done(false);
            signal?.addEventListener("abort", aborted, { once: true });
            if (signal?.aborted)
                aborted();
            else
                source.subscribe(subscriber);
        });
    }
    /**
     * The source failed: what was pending goes (a value a failure followed is stale), a pending retry or settle is
     * dropped, and the next call waits for the next value, as a whole value; a running call runs on.
     */
    #failure() {
        const state = this.#state;
        if (state.kind === "ended")
            return;
        this.#failed = true;
        this.#pending = undefined;
        this.#ops.take();
        this.#basis = "none";
        if (state.kind === "backoff" || state.kind === "settling") {
            clearTimeout(state.timer);
            this.#state = { kind: "idle" };
        }
    }
    /**
     * A frame of the watch: kept as the newest; it is called at once when nothing runs or waits, during a backoff too
     * (the backoff ends); while a call runs or settles it waits for the next call.
     */
    #frame(call, trigger) {
        const state = this.#state;
        if (state.kind === "ended")
            return;
        this.#failed = false;
        this.#pending = { value: call.value };
        this.#trigger = trigger;
        if (!this.#native) {
            // A JSON watch's call, as its class decided.
            const { ops, retired } = call;
            this.#ops.push(ops);
            if (retired)
                this.#retired = true;
        }
        if (state.kind === "backoff")
            clearTimeout(state.timer);
        if (state.kind === "backoff" || state.kind === "idle")
            this.#next();
    }
    /** Makes the next call from the pending frame, if there is one and the owner still runs; otherwise idles. */
    #next() {
        const pending = this.#pending;
        if (pending === undefined || this.#aborted()) {
            this.#state = { kind: "idle" };
            return;
        }
        this.#pending = undefined;
        const { value } = pending;
        this.#state = { kind: "calling" };
        this.#last = value;
        const trigger = this.#trigger;
        this.#trigger = undefined;
        void call(this.#owner, this.#declaration.at, this.#invocation(value), trigger).then((end) => this.#called(end));
    }
    /**
     * The handler's call with `value`: a native one with the value alone, a JSON one with the folded ops or the whole
     * value, and whether a retirement came since the last call.
     */
    #invocation(value) {
        const { fn } = this.#declaration;
        // The overloads typed `fn` for its source's kind, which the watch decided.
        if (this.#native)
            return (ctx) => fn({ kind: "value", value }, ctx);
        const taken = this.#ops.take();
        // A JSON source's values are JSON.
        const ops = this.#basis === "none" || taken.kind === "replace" ? [["r", value]] : taken.ops;
        const retired = this.#retired;
        this.#retired = false;
        this.#lastRetired = retired;
        return (ctx) => fn({ kind: "value", value, ops, retired }, ctx);
    }
    /**
     * A call settled. After a success the next frame's ops build on it, and changes that arrived during the call are
     * called after one macrotask (`settling`). After a throw (reported) the backoff always starts, also when changes
     * arrived during the call (a handler that changes its own source and throws would feed itself otherwise); its timer
     * calls with the newest value, or the last call's, as a whole value.
     */
    #called(end) {
        const { called } = end;
        if (this.#state.kind === "ended" || called.kind === "done" || this.#aborted())
            callEnded(end, this.#owner, undefined);
        if (this.#state.kind === "ended")
            return;
        if (called.kind === "done") {
            this.#basis = "last";
            this.#delay = undefined;
            if (this.#pending === undefined)
                this.#state = { kind: "idle" };
            else
                this.#state = { kind: "settling", timer: setTimeout(() => this.#next(), 0) };
            return;
        }
        if (this.#aborted())
            return;
        failed(this.#owner, this.#declaration.at, called.error);
        this.#basis = "none";
        // The handler may not have applied the retirement either.
        if (this.#lastRetired)
            this.#retired = true;
        this.#delay = nextDelay(this.#delay);
        // The source failed meanwhile: the retry waits for its next value, never the stale last one.
        if (this.#failed) {
            callEnded(end, this.#owner, undefined);
            this.#state = { kind: "idle" };
            return;
        }
        callEnded(end, this.#owner, this.#delay);
        const timer = setTimeout(() => {
            this.#pending ??= { value: this.#last };
            this.#next();
        }, this.#delay);
        this.#state = { kind: "backoff", timer };
    }
    /** The watch ended: the owner ended (aborted), or the source ended (no report) or failed (reported once). */
    #end(end) {
        const state = this.#state;
        this.#state = { kind: "ended" };
        if (state.kind === "settling" || state.kind === "backoff")
            clearTimeout(state.timer);
        this.#pending = undefined;
        this.#ops.take();
        this.#retired = false;
        if (end.kind === "failed" && !this.#aborted())
            failed(this.#owner, this.#declaration.at, end.error);
    }
    #aborted() {
        return this.#owner.context.abortSignal?.aborted === true;
    }
}
//# sourceMappingURL=routines.js.map