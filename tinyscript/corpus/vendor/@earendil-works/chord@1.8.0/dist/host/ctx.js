// The `ctx` a method handler gets (§8): its call's context, who called, the calling host's incarnation, call-scoped
// references and child spans (`ctx.trace`, slice 9), its node of the call chain (old work during a reload); and the
// abort signal of a call's context, linked to long-lived sources until it settles.
import { abortFrom } from "../context/abort-origin.js";
import { withAbortSignal, withoutAbortSignal, withTelemetry } from "../context/index.js";
import { ChordError } from "../data/index.js";
import { ended, untraced } from "../telemetry.js";
import { CALL_CHAIN } from "./old-work.js";
/**
 * The ctx of one handler run (or root scope): its references are released by `settle` when it settled. A method
 * call's ctx is its own node of the call chain (`on`: the attempt it runs on), so the chain costs no allocation.
 */
export class CallContext {
    principal;
    incarnation;
    #context;
    #host;
    /** The attempt a method call runs on; `undefined` for a root scope, a routine or a job run (no chain node). */
    #on;
    /** The references taken with `get`; `undefined` once the handler settled. */
    #references = [];
    /** Aborted when the handler settles: a `get` still waiting gives up and releases its reference. By the first. */
    #settling;
    constructor(context, caller, host, on) {
        this.#context = context;
        this.principal = caller.principal;
        this.incarnation = caller.incarnation;
        this.#host = host;
        this.#on = on;
    }
    get abortSignal() {
        return this.#context.abortSignal;
    }
    get telemetry() {
        return this.#context.telemetry;
    }
    value(key) {
        // A method call's ctx is its chain node; the key's type is `CallNode`, which this is.
        if (key.token === CALL_CHAIN.token && this.#on !== undefined)
            return this;
        return this.#context.value(key);
    }
    /** The attempt its handler runs on (only read through `CALL_CHAIN`, which a method call's ctx answers). */
    get on() {
        return this.#on;
    }
    /** The chain of the call that made this one. */
    up() {
        return this.#context.value(CALL_CHAIN);
    }
    toString() {
        return `${this.#context}.Ctx`;
    }
    /** Its host's `chord.host`, for its child spans. */
    get spanHost() {
        return this.#host.spanHost;
    }
    async get(Type, params, options = {}) {
        // A settled scope refuses `released` whatever aborted it; an aborted call creates nothing.
        if (this.#references === undefined)
            throw settled(Type);
        this.#context.abortSignal?.throwIfAborted();
        // Made for the caller: its principal and its origin's incarnation travel with the reference's holds.
        const caller = { principal: this.principal, incarnation: this.incarnation };
        this.#settling ??= new AbortController();
        // Under this ctx itself: the getter belongs to the call's chain (old work during a reload).
        const scoped = withLinkedAbortSignal(this.#settling.signal, this);
        let binding;
        try {
            binding = await this.#host.acquire(Type, params, caller, scoped.context, options);
        }
        catch (error) {
            throw this.#references === undefined ? settled(Type) : error;
        }
        finally {
            scoped.release();
        }
        // A get that finished in the turn its handler settled: nobody releases its reference later.
        if (this.#references === undefined) {
            binding.release();
            throw settled(Type);
        }
        this.#references.push(binding);
        // The binding was built from `Type`'s members.
        return binding.reference;
    }
    trace(name, attributes, fn) {
        return traceUnder(this, name, attributes, fn);
    }
    /** Its child under `span` (`ctx.trace`), every member kept. */
    traced(span) {
        return new SpanCtx(this, span);
    }
    /** The handler settled: its references are released, waiting gets give up, and `get` throws from now on. */
    settle() {
        const references = this.#references ?? [];
        this.#references = undefined;
        this.#settling?.abort();
        for (const binding of references)
            binding.release();
    }
}
/**
 * `ctx.trace` of `ctx`: `fn` in a child span with its child ctx; with nothing recorded, `fn` with `ctx` itself. Either
 * way a synchronous throw of `fn` rejects (review L5: recording changes nothing `fn` sees but its span).
 */
function traceUnder(ctx, name, attributes, fn) {
    const parent = ctx.telemetry;
    // Plugin code: a synchronous throw becomes the rejection.
    if (untraced(parent))
        return (async () => fn(ctx))();
    return parent.startSpan({ name, attributes: { "chord.host": ctx.spanHost, ...attributes } }, async (span) => {
        try {
            return await fn(ctx.traced(span));
        }
        catch (error) {
            ended(span, "trace_failed", error, ctx.abortSignal);
            throw error;
        }
    });
}
/** A ctx under a child span (`ctx.trace`): its parent's caller, signal and references, `telemetry` the span. */
export class SpanCtx {
    #parent;
    #context;
    constructor(parent, span) {
        this.#parent = parent;
        this.#context = withTelemetry(span, parent);
    }
    /** Its host's `chord.host`, for its child spans. */
    get spanHost() {
        return this.#parent.spanHost;
    }
    get principal() {
        return this.#parent.principal;
    }
    get incarnation() {
        return this.#parent.incarnation;
    }
    get abortSignal() {
        return this.#context.abortSignal;
    }
    get telemetry() {
        return this.#context.telemetry;
    }
    value(key) {
        return this.#context.value(key);
    }
    toString() {
        return `${this.#parent}.Trace`;
    }
    get(Type, params, options) {
        return this.#parent.get(Type, params, options);
    }
    trace(name, attributes, fn) {
        return traceUnder(this, name, attributes, fn);
    }
    /** Its child under `span`, of its own kind. */
    traced(span) {
        return new SpanCtx(this, span);
    }
}
function settled(Type) {
    return new ChordError({
        code: "released",
        reason: "settled",
        message: `${Type.name}: ctx.get after its call settled`,
    });
}
/**
 * A child of `context` aborted by `signal` and by the caller's signal (the caller's reason first) until `release()`,
 * which the call runs when it settles; it remembers which aborted it (`abortOrigin`). Not `AbortSignal.any`: before
 * Node 24.16.0 it keeps cleanup entries per call for as long as its sources live (nodejs/node#62367), and a call's
 * sources (its attempt, its reference) live long.
 * Without a caller's signal the child is aborted by `signal` itself and `release` does nothing.
 */
export function withLinkedAbortSignal(signal, context) {
    const caller = context.abortSignal;
    if (caller === undefined)
        return { context: withAbortSignal(signal, context), release: NOTHING };
    const linked = new AbortController();
    const listeners = [caller, signal].map((source) => {
        const forward = () => {
            release();
            abortFrom(linked, source);
        };
        return [source, forward];
    });
    const release = () => {
        for (const [source, forward] of listeners)
            source.removeEventListener("abort", forward);
    };
    const aborted = listeners.find(([source]) => source.aborted);
    if (aborted !== undefined)
        abortFrom(linked, aborted[0]);
    else
        for (const [source, forward] of listeners)
            source.addEventListener("abort", forward, { once: true });
    return { context: withAbortSignal(linked.signal, withoutAbortSignal(context)), release };
}
const NOTHING = () => { };
//# sourceMappingURL=ctx.js.map