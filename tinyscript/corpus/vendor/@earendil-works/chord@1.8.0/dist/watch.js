// Watch handles: the watch types and the one implementation of their lifecycle, for JSON and native values.
import { withoutAbortSignal } from "./context/index.js";
import { PendingOps } from "./delta/index.js";
const STOPPED = { kind: "stopped" };
const ABORTED = { kind: "aborted" };
const ENDED = { kind: "ended" };
/**
 * The lifecycle both handles share: serialized delivery and termination. A source feeds it and ends it explicitly;
 * termination drops every reference the watch holds into its source, so a stopped watch that is still referenced keeps
 * nothing but its last value alive. Subclasses keep what is pending, each call apart from its frame's context, so the
 * call a listener gets carries nothing but its data.
 */
class WatchLifecycle {
    #detach;
    #report;
    #closed = Promise.withResolvers();
    #value;
    #listener;
    #started = false;
    #scheduled = false;
    #running = false;
    /** Set by `endAfterDelivery()`: the source sends nothing more; the watch ends `ended` once it delivered the rest. */
    #ending = false;
    /** Set once, by `#terminate()`. */
    #end;
    #abortSignal;
    #abortListener;
    constructor(value, detach, report) {
        this.#value = value;
        this.#detach = detach;
        this.#report = report;
    }
    get value() {
        return this.#value;
    }
    get closed() {
        return this.#closed.promise;
    }
    start(listener) {
        if (this.#started)
            throw new Error("Watch is already started");
        if (this.#end !== undefined)
            throw new Error("Watch is stopped");
        this.#started = true;
        this.#listener = listener;
        this.#schedule();
    }
    stop() {
        this.#terminate(STOPPED);
        return this.#closed.promise;
    }
    /** End the watch `aborted` when `signal` aborts; installed once. */
    observeAbort(signal) {
        if (this.#abortSignal !== undefined)
            throw new Error("Watch abort is already installed");
        if (this.#end !== undefined)
            return;
        this.#abortSignal = signal;
        this.#abortListener = () => this.abort();
        signal.addEventListener("abort", this.#abortListener, { once: true });
        if (signal.aborted)
            this.abort();
    }
    /** End the watch `aborted`: its acquisition context was aborted. */
    abort() {
        this.#terminate(ABORTED);
    }
    /**
     * End the watch with `end` at once, dropping what is pending: the source closed (`ended`), or failed for good
     * (`failed`). A failure the source may recover from is a `failed` call instead (`fail()`).
     */
    end(end) {
        this.#terminate(end);
    }
    /**
     * The source sends nothing more after its last frames, such as a retirement: take no more frames, deliver what is
     * pending, then end `ended`, after the running call returns, if one runs. Until then the watch stays attached, so
     * `end()`, `stop()`, an abort, and a throwing listener still end it first; a watch never started keeps what is
     * pending until one of them or `start()`.
     */
    endAfterDelivery() {
        if (this.#end !== undefined || this.#ending)
            return;
        this.#ending = true;
        if (!this.#running && this.pendingContext === undefined)
            this.#terminate(ENDED);
    }
    /** Whether the watch still takes frames: it has not ended, and its source has not ended. */
    get open() {
        return this.#end === undefined && !this.#ending;
    }
    /** Something became pending: deliver it once started, never inline. */
    pending() {
        if (this.#started)
            this.#schedule();
    }
    #schedule() {
        if (this.#scheduled || this.#running || this.#end !== undefined)
            return;
        this.#scheduled = true;
        queueMicrotask(() => {
            this.#scheduled = false;
            void this.#drain();
        });
    }
    /**
     * Deliver until nothing is pending; what arrives during a call is taken after it returns. A watch whose source ended
     * ends once it delivered the rest and its last call returned.
     */
    async #drain() {
        if (this.#running || this.#end !== undefined || !this.#started)
            return;
        this.#running = true;
        try {
            while (this.#end === undefined) {
                const listener = this.#listener;
                if (listener === undefined)
                    break;
                const frameContext = this.pendingContext;
                if (frameContext === undefined) {
                    if (this.#ending)
                        this.#terminate(ENDED);
                    break;
                }
                const call = this.next();
                if (call.kind === "value")
                    this.#value = call.value;
                try {
                    await listener(call, withoutAbortSignal(frameContext));
                }
                catch (error) {
                    if (this.#end === undefined) {
                        this.#report?.(error);
                        this.#terminate({ kind: "listener_error", error: toError(error) });
                    }
                    break;
                }
            }
        }
        finally {
            this.#running = false;
        }
    }
    /**
     * End the watch, once: detach, drop what is pending and every reference into the source, and settle `closed`. A
     * callback already running keeps running.
     */
    #terminate(end) {
        if (this.#end !== undefined)
            return;
        this.#end = end;
        const detach = this.#detach;
        this.#detach = undefined;
        this.#report = undefined;
        this.#listener = undefined;
        this.release();
        if (this.#abortListener !== undefined)
            this.#abortSignal?.removeEventListener("abort", this.#abortListener);
        this.#abortSignal = undefined;
        this.#abortListener = undefined;
        detach?.();
        this.#closed.resolve(end);
    }
}
function toError(error) {
    if (error instanceof Error)
        return error;
    try {
        return new Error(String(error));
    }
    catch {
        return new Error(Object.prototype.toString.call(error));
    }
}
/**
 * The watch handle of a JSON source. Frames that arrive before `start()` or while the listener runs wait in one
 * `PendingOps` queue; the next call gets the newest value, the folded ops of every frame since the previous call (or
 * `[["r", newest]]` after the queue overflowed), `retired` when any of them was a retirement, and the newest frame's
 * context. A frame delivered alone is passed on as the source made it. A failure (`fail()`) drops the pending frames and
 * waits as one `failed` call; a value after it replaces it, and the first value call after a failure is `[["r",
 * value]]`. `detach` unsubscribes it from its source on termination; `report` gets a listener's throw, which also ends
 * the watch.
 */
export class Watch extends WatchLifecycle {
    #ops = new PendingOps();
    /**
     * The source's call while it is the only frame pending: the call passes it on, with no allocation. A second frame
     * drops it, so its ops stay only as long as `PendingOps` keeps them (folded, or dropped by an overflow).
     */
    #lone;
    /** The newest frame's value and context, while a call is pending; the context also marks that one is. */
    #newestValue;
    #newestContext;
    /** A pending frame was a retirement. */
    #retired = false;
    /** The newest frame was a failure: the next call is this. */
    #failure;
    /** A failure came after the last value call: the next value call replaces the root, and ops are not kept. */
    #replace = false;
    /**
     * Queue the frame `call`. A value's ops turn the previous value into it, and `retired` says the document the watch
     * follows was retired, which the next value call reports however many frames it folds; a failure is `fail()`.
     */
    advance(call, context) {
        if (call.kind === "failed") {
            this.#fail(call, context);
            return;
        }
        if (!this.open)
            return;
        if (this.#replace) {
            this.#failure = undefined;
        }
        else {
            this.#lone = this.#newestContext === undefined ? call : undefined;
            this.#ops.push(call.ops);
        }
        this.#newestValue = call.value;
        this.#newestContext = context;
        if (call.retired)
            this.#retired = true;
        this.pending();
    }
    /**
     * Queue a failure the source may recover from: the pending frames are dropped (`value` keeps the last delivered
     * value), the listener gets `{ kind: "failed", error }`, and the next value arrives as `[["r", value]]`.
     */
    fail(error, context) {
        this.#fail({ kind: "failed", error }, context);
    }
    #fail(call, context) {
        if (!this.open)
            return;
        this.#ops.take();
        this.#lone = undefined;
        this.#newestValue = undefined;
        this.#failure = call;
        this.#newestContext = context;
        this.#replace = true;
        this.pending();
    }
    get pendingContext() {
        return this.#newestContext;
    }
    next() {
        // After a failure the call is that failure, or the value after it; otherwise one field read decides.
        if (this.#replace)
            return this.#nextAfterFailure();
        const lone = this.#lone;
        // Set with the context, which says a frame is pending.
        const value = this.#newestValue;
        const batch = this.#ops.take();
        const retired = this.#retired;
        this.#lone = undefined;
        this.#newestValue = undefined;
        this.#newestContext = undefined;
        this.#retired = false;
        // One frame never folds or overflows: its call is the listener's.
        if (lone !== undefined)
            return lone;
        // Values of a JSON watch are JSON; `T` is the source's narrower or wider view of them (e.g. a typed document).
        const ops = batch.kind === "ops" ? batch.ops : [["r", value]];
        return { kind: "value", value, ops, retired };
    }
    /** The pending failure, or the value after one as a root replacement (no ops were kept since the failure). */
    #nextAfterFailure() {
        const failure = this.#failure;
        this.#newestContext = undefined;
        if (failure !== undefined) {
            this.#failure = undefined;
            return failure;
        }
        const value = this.#newestValue;
        const retired = this.#retired;
        this.#newestValue = undefined;
        this.#retired = false;
        this.#replace = false;
        return { kind: "value", value, ops: [["r", value]], retired };
    }
    release() {
        this.#ops.take();
        this.#lone = undefined;
        this.#newestValue = undefined;
        this.#newestContext = undefined;
        this.#retired = false;
        this.#failure = undefined;
        this.#replace = false;
    }
}
/** Maximum values retained behind one unavailable native watch listener. */
const MAX_PENDING_NATIVE_VALUES = 100;
/**
 * The watch handle of a native source: every value in order, one call each; past 100 pending values they collapse to
 * one, `replace()` or by default the newest value. A failure (`fail()`) drops the pending values and waits as one
 * `failed` call; a value after it replaces it. `detach` and `report` as for `Watch`.
 */
export class NativeWatch extends WatchLifecycle {
    /**
     * Pending values in order, each followed by its frame's context, from `#head` on. Values are kept raw: the call a
     * listener gets is built when it is taken, so a value an overflow drops costs no object. A read index instead of
     * `shift()` takes a backlog in constant time per value; taken slots are cleared at once, the array is emptied once
     * all of it was taken, and its taken prefix dropped after 100 values.
     */
    #pending = [];
    #head = 0;
    #replace;
    /** A pending failure and its frame's context; nothing else is pending meanwhile. */
    #failure;
    #failureContext;
    constructor(value, detach, report, replace) {
        super(value, detach, report);
        this.#replace = replace;
    }
    /** Queue `value`, the source's new value; it replaces a pending failure. */
    advance(value, context) {
        if (!this.open)
            return;
        this.#failure = undefined;
        this.#failureContext = undefined;
        if (this.#pending.length - this.#head < 2 * MAX_PENDING_NATIVE_VALUES) {
            this.#pending.push(value, context);
        }
        else {
            this.#pending.length = 0;
            this.#head = 0;
            this.#pending.push(this.#replace === undefined ? value : this.#replace(), context);
        }
        this.pending();
    }
    /**
     * Queue a failure the source may recover from: the pending values are dropped (`value` keeps the last delivered
     * value), and the listener gets `{ kind: "failed", error }`.
     */
    fail(error, context) {
        if (!this.open)
            return;
        this.#pending.length = 0;
        this.#head = 0;
        this.#failure = { kind: "failed", error };
        this.#failureContext = context;
        this.pending();
    }
    get pendingContext() {
        // The slot after a value holds its context; past the end it is empty.
        return this.#failureContext ?? this.#pending[this.#head + 1];
    }
    next() {
        const failure = this.#failure;
        if (failure !== undefined) {
            this.#failure = undefined;
            this.#failureContext = undefined;
            return failure;
        }
        const head = this.#head;
        const pending = this.#pending;
        // The slot at `#head` holds a value.
        const value = pending[head];
        if (head + 2 === pending.length) {
            pending.length = 0;
            this.#head = 0;
        }
        else if (head + 2 >= 2 * MAX_PENDING_NATIVE_VALUES) {
            // A backlog that never drains: drop the taken prefix, at most once per 100 values, so the array stays bounded.
            pending.copyWithin(0, head + 2);
            pending.length -= head + 2;
            this.#head = 0;
        }
        else {
            pending[head] = undefined;
            pending[head + 1] = undefined;
            this.#head = head + 2;
        }
        return { kind: "value", value };
    }
    release() {
        this.#pending.length = 0;
        this.#head = 0;
        this.#replace = undefined;
        this.#failure = undefined;
        this.#failureContext = undefined;
    }
}
//# sourceMappingURL=watch.js.map