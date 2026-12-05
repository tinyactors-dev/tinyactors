// Chord's JSON watchables: sources (documents and derives, with their watches and dependent derives) and constants.
import { awaitWithContext } from "../context/index.js";
import { ChordError } from "../data/index.js";
import { Watch } from "../watch.js";
import { Dependents } from "./dependents.js";
/**
 * No value to start at (a `WatchStart`), shared: nothing is built to say so; the `not_ready` a read throws is built
 * only where it is thrown (`Source.unreadable`).
 */
export const NONE_START = { kind: "none" };
/**
 * An error Chord hands to apps (a failure call, a report), its stack made text first: until then V8 keeps the frames'
 * receivers, which would keep the host behind the throw alive for as long as an app keeps the error.
 */
export function handedOut(error) {
    if (error instanceof Error)
        void error.stack;
    return error;
}
const ENDED = { kind: "ended" };
/**
 * A changing value on a host (a singleton document, a derive, a replica): its watches and subscribers get one frame
 * per batch that changed it, and the derives reading it are marked dirty when it changes.
 */
export class Source {
    /** Derives reading this source (and references' members forwarding to some); each removes itself when it stops. */
    dependents = new Dependents();
    batch;
    /** Its watches and subscribers, each made by its first: most sources (a reference's members) never have one. */
    #watches;
    #subscribers;
    /**
     * How many follow it (ERNDL-1242): its watches, its subscribers and whatever follows it on their behalf (a derive or a
     * reference's member that is followed, an object for its plain members, a reader for its arguments).
     */
    #followers = 0;
    constructor(batch) {
        this.batch = batch;
    }
    /** How many follow it: a source nobody follows may let go of its value (a paused reader, design §11). */
    get followers() {
        return this.#followers;
    }
    /** One more follows it; the first makes it `followed()`. */
    follow() {
        if (this.#followers++ === 0)
            this.followed();
    }
    /** One fewer follows it (one that followed it); the last makes it `unfollowed()`. */
    unfollow() {
        if (--this.#followers === 0)
            this.unfollowed();
    }
    /** Something follows it now and nothing did: a derive follows its sources, a paused reader reads again. */
    followed() { }
    /** Nothing follows it any more: a derive lets go of its sources, a reader pauses a microtask later. */
    unfollowed() { }
    /** Whether a watch or a subscriber follows this source. */
    get watched() {
        return (this.#watches?.size ?? 0) > 0 || (this.#subscribers?.size ?? 0) > 0;
    }
    /**
     * A watch of it; a source with no value yet because nothing followed it (a paused reader) is followed until its first
     * value or failure (`openWhenValued`), then watched.
     */
    async watch(context) {
        if (valueless(this))
            return openWhenValued(this, () => this.openWatch(context), context);
        return this.openWatch(context);
    }
    /**
     * `watch` without the Promise, for references, which must register the watch before anything else runs. On a failed
     * source it opens at the last good value and its first call is the failure; with no value to start at it throws the
     * failure.
     */
    openWatch(context) {
        this.batch.assertOutside("watch");
        const start = this.start();
        if (start.kind === "none")
            throw this.unreadable();
        if (start.kind === "failed" && start.last === undefined)
            throw start.error;
        const value = start.kind === "value" ? start.value : start.last;
        this.#watches ??= new Set();
        const watches = this.#watches;
        const watch = new Watch(value, () => {
            watches.delete(watch);
            this.unfollow();
        }, this.batch.reportListener);
        watches.add(watch);
        this.follow();
        if (context.abortSignal !== undefined)
            watch.observeAbort(context.abortSignal);
        if (start.kind === "failed")
            watch.fail(start.error, context);
        return watch;
    }
    /**
     * What a read of it throws while its start is `none` (the `not_ready` that says why), built only when asked: a
     * watch that cannot start throws it.
     */
    unreadable() {
        try {
            void this.value;
        }
        catch (error) {
            return error;
        }
        // A source whose start is none has no value to read: never reached.
        return undefined;
    }
    /**
     * What a new watch starts at; a source that can fail and recover tells its failure (`WatchStart`). Total: a value that
     * throws is a failure with nothing to start at (a followed source read before it attached), so a derive or a reader
     * asking whether a source has a value gets an answer.
     */
    start() {
        try {
            return { kind: "value", value: this.value };
        }
        catch (error) {
            return { kind: "failed", error, last: undefined };
        }
    }
    /** Feeds `subscriber` every frame from now on, inside each batch; the caller took the current value first. */
    subscribe(subscriber) {
        this.#subscribers ??= new Set();
        if (this.#subscribers.has(subscriber))
            return;
        this.#subscribers.add(subscriber);
        this.follow();
    }
    unsubscribe(subscriber) {
        if (this.#subscribers?.delete(subscriber) === true)
            this.unfollow();
    }
    /** Records a change in the current batch: listed for a frame when watched, and every dependent marked dirty. */
    changed() {
        if (this.watched)
            this.batch.changed(this);
        this.dependents.invalidate();
    }
    /**
     * Records a retirement of this source's document in the current batch: every derive reading it, directly or
     * through other derives, carries the flag on in its frame (rule 21). Called after `changed`.
     */
    retiredInBatch() {
        // Allocated only for a retirement, which is rare.
        const visited = new Set();
        this.dependents.sourceRetired(visited);
    }
    /** Queues one frame on every watch and feeds it to every subscriber. */
    publish(value, ops, retired, context) {
        this.forward({ kind: "value", value, ops, retired }, context);
    }
    /** Queues `call` on every watch and feeds it to every subscriber, as it is (a reference's member passes one on). */
    forward(call, context) {
        if (this.#watches !== undefined)
            for (const watch of this.#watches)
                watch.advance(call, context);
        if (this.#subscribers !== undefined)
            for (const subscriber of this.#subscribers)
                subscriber.advance(call, context);
    }
    /**
     * Gives every watch and subscriber one failure call (design §11): the source cannot compute its value now and may
     * recover; they stay open, and its next value is `[["r", value]]`.
     */
    failWatches(error, context) {
        this.forward({ kind: "failed", error: handedOut(error) }, context);
    }
    /**
     * Ends every watch and subscriber for good once what they were given is delivered (a followed runtime ended after a
     * last call, Durable's `endAfterDelivery`): `ended`; nothing follows.
     */
    endWatchesAfterDelivery() {
        if (this.#watches !== undefined)
            for (const watch of [...this.#watches])
                watch.endAfterDelivery();
        if (this.#subscribers === undefined || this.#subscribers.size === 0)
            return;
        const subscribers = [...this.#subscribers];
        this.#subscribers.clear();
        for (const subscriber of subscribers) {
            this.unfollow();
            subscriber.endAfterDelivery();
        }
    }
    /** Ends every watch and subscriber for good (its owner ended): `ended`; nothing follows. */
    endWatches() {
        // Ending detaches, which deletes the current entry (safe while iterating) and runs no listener.
        if (this.#watches !== undefined)
            for (const watch of this.#watches)
                watch.end(ENDED);
        if (this.#subscribers === undefined || this.#subscribers.size === 0)
            return;
        // A copy: a subscriber may unsubscribe as it ends.
        const subscribers = [...this.#subscribers];
        this.#subscribers.clear();
        for (const subscriber of subscribers) {
            this.unfollow();
            subscriber.end(ENDED);
        }
    }
}
/** A watchable that never changes (start data, §18); usable as a state member and as a derive source. */
export function constant(value) {
    // The constant holds `value` as it was given.
    return new Constant(value);
}
/** The watchable behind `constant(value)`: its watches never get a frame and end only by stop or cancellation. */
export class Constant {
    value;
    constructor(value) {
        this.value = value;
    }
    async watch(context) {
        return this.openWatch(context);
    }
    /** As `Source.openWatch`; nothing is delivered, so nothing is reported. */
    openWatch(context) {
        const watch = new Watch(this.value, () => { }, () => { });
        if (context.abortSignal !== undefined)
            watch.observeAbort(context.abortSignal);
        return watch;
    }
}
/** Whether `source` has no value yet because nothing followed it, or it has not run yet (its start is `none`). */
export function valueless(source) {
    return source.start().kind === "none";
}
/** Whether `error` is `not_ready`: a value read before it exists. */
export function notReady(error) {
    return error instanceof ChordError && error.code === "not_ready";
}
/**
 * `open()` once `source`, `valueless` now, has a value or a failure to start a watch at, following it meanwhile
 * (ERNDL-1242: a paused reader runs, a replica's member is asked of its provider) until `open` made what follows it
 * from then on (a watch): its follow is never let go in between, so nothing pauses it. Rejects when `context` aborts. A
 * failure first lets `open` throw it, as for a source that never had a value.
 */
export async function openWhenValued(source, open, context) {
    const first = Promise.withResolvers();
    const waiting = {
        advance: () => first.resolve(),
        end: () => first.resolve(),
        endAfterDelivery: () => first.resolve(),
    };
    source.subscribe(waiting);
    try {
        // Followed now, it may have one at once (a followed member over a document of this host).
        if (valueless(source))
            await awaitWithContext(first.promise, context);
        return open();
    }
    finally {
        source.unsubscribe(waiting);
    }
}
//# sourceMappingURL=watchable.js.map