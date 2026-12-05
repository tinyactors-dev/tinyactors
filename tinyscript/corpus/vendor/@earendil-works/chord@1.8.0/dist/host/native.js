// Natives (§13): the handle `self.open` returns, a value opened during activation and closed with a reason when its
// attempt ends; `within`, which bounds a close or a drain by a timeout; and the drain's admission of running work.
import { withAbortSignal, withTelemetry } from "../context/index.js";
import { ChordError } from "../data/index.js";
import { chordSpans, ended, spanFailed, untraced } from "../telemetry.js";
/** One native of one attempt: opened at most once, closed exactly once. */
export class NativeHandle {
    #open;
    #close;
    #closeTimeout;
    #owner;
    #state = { kind: "unopened" };
    constructor(open, close, closeTimeout, owner) {
        this.#open = open;
        this.#close = close;
        this.#closeTimeout = closeTimeout;
        this.#owner = owner;
    }
    get value() {
        const state = this.#state;
        if (state.kind === "open")
            return state.value;
        const name = this.#name();
        if (state.kind === "unopened" || state.kind === "opening") {
            throw new ChordError({ code: "not_ready", message: `${name}: not open yet` });
        }
        throw new ChordError({ code: "released", reason: "closed", message: `${name}: closed` });
    }
    /**
     * Opens the value in its `chord.open` span (under `context`'s, its attempt's); one that arrives after its attempt was
     * abandoned is closed at once, a failure reported.
     */
    async open(context) {
        this.#state = { kind: "opening" };
        const parent = context.telemetry;
        if (untraced(parent)) {
            await this.#opened(await this.#open(context));
            return;
        }
        const { host, type, position } = this.#owner;
        await chordSpans(parent)("chord.open", { "chord.host": host, type, native: position }, async (span) => {
            let value;
            try {
                value = await this.#open(withTelemetry(span, context));
            }
            catch (error) {
                // An open its attempt abandoned (a deadline, an end) was cancelled: no error.
                ended(span, "open_failed", error, context.abortSignal);
                throw error;
            }
            await this.#opened(value);
        });
    }
    /** Closes the value if it is open (a pending open's value is closed when it arrives); resolves with a throw. */
    async close(reason) {
        const state = this.#state;
        this.#state = state.kind === "opening" ? { kind: "abandoned", reason } : { kind: "closed" };
        return state.kind === "open" ? this.#closeValue(state.value, reason) : undefined;
    }
    /** Keeps the value an open resolved with, or closes it at once when the native was closed meanwhile. */
    async #opened(value) {
        const state = this.#state;
        if (state.kind !== "abandoned") {
            this.#state = { kind: "open", value };
            return;
        }
        this.#state = { kind: "closed" };
        const failure = await this.#closeValue(value, state.reason);
        if (failure !== undefined)
            this.#owner.report(failure);
    }
    /**
     * Runs the close under the object's context (in a `chord.close` root span), aborted at the close timeout, and waits
     * for it up to then; longer is reported.
     */
    async #closeValue(value, reason) {
        const { telemetry, host, type, position } = this.#owner;
        if (untraced(telemetry))
            return this.#closeWithin(value, reason, this.#owner.context);
        const attributes = { "chord.host": host, type, native: position, reason: reason.kind };
        return chordSpans(telemetry)("chord.close", attributes, async (span) => {
            const failure = await this.#closeWithin(value, reason, withTelemetry(span, this.#owner.context));
            if (failure !== undefined)
                spanFailed(span, "close_failed", failure.error);
            return failure;
        });
    }
    /** `#closeValue`'s close under `context`. */
    async #closeWithin(value, reason, context) {
        const { object, position, report } = this.#owner;
        const at = { object, native: { kind: "native", position } };
        const timeout = new AbortController();
        const closing = (async () => this.#close(value, reason, withAbortSignal(timeout.signal, context)))();
        try {
            if ((await within(closing, this.#closeTimeout)) === "timeout") {
                timeout.abort(new ChordError({ code: "aborted", message: `${this.#name()}: close timed out` }));
                report({ kind: "close_timeout", ...at });
            }
            return undefined;
        }
        catch (error) {
            return { kind: "close_failed", ...at, error };
        }
    }
    #name() {
        return `${this.#owner.object} native #${this.#owner.position}`;
    }
}
/** Whether `promise` settled within `ms` (it rejects when `promise` does first); `promise` itself runs on. */
export async function within(promise, ms) {
    let timer;
    const timeout = new Promise((resolve) => {
        timer = setTimeout(resolve, ms, "timeout");
    });
    try {
        return await Promise.race([promise.then(() => "settled"), timeout]);
    }
    finally {
        clearTimeout(timer);
    }
}
/** Whether the `size` pieces of work in `drain` settled within `ms` (at once when there is none). */
export async function drained(drain, size, ms) {
    return size === 0 ? "settled" : within(Promise.allSettled(drain), ms);
}
//# sourceMappingURL=native.js.map