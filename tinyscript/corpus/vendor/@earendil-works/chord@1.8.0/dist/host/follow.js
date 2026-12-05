// Followed sources (slice 6b D9, R4, §3): `self.follow(attach)`, a Chord source over a synchronous observer of another
// runtime (Durable's `observeConversation`, `observeTaskGraph`, `observeDoc`). Attached during its attempt's
// activation, detached at the attempt's end. Calls inside a running batch (Durable adopting in the store's commit step)
// are marked in that batch, calls outside one are grouped into one batch on the next microtask, so a derive over two
// views of one commit computes once with both changes. `self.follow(over, attach)` is this source over an attach that
// attaches again to each value of `over` (`follow-over.ts`).
import { ChordError } from "../data/index.js";
import { Source } from "../state/internal.js";
const NO_OPS = [];
const ENDED = { kind: "ended" };
/** A followed source: the runtime's value, its calls applied in order, its frames delivered in the host's batch. */
export class FollowSource extends Source {
    #attach;
    #owner;
    #state = { kind: "attaching", end: undefined };
    #value;
    /** Whether its attempt went live: before, a `failed` call is the activation's failure, as a `failed` end. */
    #live = false;
    /** Its failure while it is a failed member (a `failed` call), its last value kept. */
    #failed;
    /** Calls not applied yet: before the attachment resolved (only the last), and outside a batch until the next microtask. */
    #queued = [];
    /** Whether a microtask is queued to apply `#queued` in a batch of its own. */
    #scheduled = false;
    /**
     * The runtime's end, still to reach the watches: `queued` after the queued calls' batch, `frame` after the current
     * batch's frame (a retirement and an end in one batch: the retirement first).
     */
    #ending = "none";
    /** The ops of the current batch's frame (kept only while watched), and whether a retirement came in it. */
    #ops = [];
    #retired = false;
    #listed = false;
    constructor(attach, owner, batch) {
        super(batch);
        this.#attach = attach;
        this.#owner = owner;
    }
    get value() {
        if (this.#failed !== undefined)
            throw this.#failed.error;
        if (this.#value === undefined) {
            throw new ChordError({
                code: "not_ready",
                message: `${this.#owner.label}: a followed source read before it attached`,
            });
        }
        return this.#value;
    }
    /**
     * Its value, or while it is a failed member its failure and last value; before it attached, its `not_ready` with
     * nothing to start at (`Source.start`).
     */
    start() {
        const failed = this.#failed;
        if (failed !== undefined)
            return { kind: "failed", error: failed.error, last: this.#value };
        return super.start();
    }
    /**
     * Attaches (activation, after the natives opened): the calls that came meanwhile apply on the attachment's value,
     * and an end that came meanwhile takes effect then (the value stays). A rejected attachment, `undefined` (an absent
     * address), or a last call before it that failed throws; an attachment arriving after its attempt detached the
     * source is detached at once.
     */
    async attach(context) {
        const observer = {
            advance: (call) => this.#advance(call),
            end: (end) => this.#end(end),
        };
        const attached = await this.#attach(observer, context);
        if (attached === undefined) {
            throw new ChordError({ code: "unavailable", message: `${this.#owner.label}: the followed address is absent` });
        }
        // Taken apart: the state keeps `detach` alone, never the attachment and with it the first value.
        const { value, detach } = attached;
        const state = this.#state;
        if (state.kind !== "attaching") {
            detach();
            return;
        }
        this.#value = value;
        // Nothing watches it yet (members are checked after this): the last call before it resolved decides (`#advance`
        // keeps only that one). Failed: the activation's failure (R4: transient, retried), never a member failed from
        // the start.
        const last = this.#queued[0];
        this.#queued = [];
        if (last?.kind === "failed") {
            // Discarded before its cleanup runs: an end the cleanup makes changes nothing, the error stays this one.
            this.#state = { kind: "detached" };
            detach();
            throw last.error;
        }
        if (last !== undefined)
            this.#value = last.value;
        this.#state = state.end?.kind === "ended" ? { kind: "ended", detach } : { kind: "attached", detach };
    }
    /** Its attempt went live: a `failed` call fails the member from now on (a flag here: a closure per follow costs 61 B). */
    live() {
        this.#live = true;
    }
    /** Its attempt ended: the observer is detached (also after the runtime ended it) and its watches end `ended`. */
    detach() {
        const state = this.#state;
        this.#state = { kind: "detached" };
        this.#queued = [];
        if (state.kind === "attached" || state.kind === "ended") {
            const { detach } = state;
            detach();
        }
        this.endWatches();
    }
    /** A watch of an ended source opens at its value and ends `ended` at once. */
    openWatch(context) {
        const watch = super.openWatch(context);
        if (this.#over)
            watch.end(ENDED);
        return watch;
    }
    /** A subscriber of an ended source (a reference's watch through its member) ends `ended` at once. */
    subscribe(subscriber) {
        if (this.#over)
            subscriber.end(ENDED);
        else
            super.subscribe(subscriber);
    }
    deliver(context) {
        const ops = this.#ops;
        const retired = this.#retired;
        this.#ops = [];
        this.#retired = false;
        this.#listed = false;
        const failed = this.#failed;
        if (failed !== undefined)
            this.failWatches(failed.error, context);
        else
            this.publish(this.#value, ops.length === 0 ? NO_OPS : ops, retired, context);
        if (this.#ending === "frame") {
            this.#ending = "none";
            this.endWatchesAfterDelivery();
        }
    }
    /** Whether nothing reaches its watches any more: ended by the runtime (what it gave delivered) or detached. */
    get #over() {
        const { kind } = this.#state;
        return (kind === "ended" && this.#ending === "none") || kind === "detached";
    }
    /**
     * A call of the runtime: before the attachment, queued; inside a running batch, applied there (after what was
     * queued); outside one, queued for one batch on the next microtask.
     */
    #advance(call) {
        const { kind } = this.#state;
        if (kind === "ended" || kind === "detached")
            return;
        // Never a member failed from the start (a derive over it would break the activation): the activation fails.
        // Before the attachment resolved the last call decides, as it is folded (`attach`).
        if (call.kind === "failed" && !this.#live && kind !== "attaching") {
            this.#owner.ended({ kind: "failed", error: call.error });
            return;
        }
        if (kind === "attaching") {
            // Before the attachment resolved only the last call counts (`attach`): one kept, the rest let go of.
            this.#queued.length = 0;
            this.#queued.push(call);
            return;
        }
        if (!this.batch.running) {
            this.#queued.push(call);
            this.#schedule();
            return;
        }
        this.#applyQueued();
        this.#apply(call);
    }
    /**
     * The runtime ended its observer (R4); its attempt is told. `ended` is final: what came before reaches the watches
     * first (the queued calls in their batch, a call of the running batch in its frame), then they end, the value
     * staying. A `failed` attempt detaches the source.
     */
    #end(end) {
        const state = this.#state;
        if (state.kind === "ended" || state.kind === "detached")
            return;
        if (state.kind === "attaching") {
            if (state.end === undefined)
                this.#state = { kind: "attaching", end };
            this.#owner.ended(end);
            return;
        }
        if (end.kind === "ended") {
            this.#state = { kind: "ended", detach: state.detach };
            if (this.#queued.length > 0 && !this.batch.running)
                this.#ending = "queued";
            else {
                // Inside a running batch the queued calls join it (none is queued outside one: they wait for their batch).
                this.#applyQueued();
                this.#endAfterFrame();
            }
        }
        this.#owner.ended(end);
    }
    /** The watches end once this batch's frame reached them, at once when the source is in none. */
    #endAfterFrame() {
        // No frame to wait for (nothing watches it): the end is over now, and a later watch ends at once.
        this.#ending = this.#listed ? "frame" : "none";
        if (!this.#listed)
            this.endWatchesAfterDelivery();
    }
    #schedule() {
        if (this.#scheduled)
            return;
        this.#scheduled = true;
        this.batch.soon(() => {
            this.#scheduled = false;
            const { kind } = this.#state;
            if (kind === "attached" || kind === "ended")
                this.#applyQueued();
            if (this.#ending === "queued")
                this.#endAfterFrame();
        }, this.#owner.context);
    }
    #applyQueued() {
        const queued = this.#queued;
        if (queued.length === 0)
            return;
        this.#queued = [];
        for (const call of queued)
            this.#apply(call);
    }
    /**
     * Applies one call inside the running batch: the new value and its ops for the frame, or the failure of a failed
     * member (a runtime's own failures are final: it ends its observer; an attach over a changing source sends them),
     * the source marked once.
     */
    #apply(call) {
        if (call.kind !== "value") {
            this.#failed = { error: call.error };
            this.#ops = [];
            this.#mark();
            return;
        }
        // A failed member's next value replaces the value whole, whatever its ops (W1).
        const ops = this.#failed === undefined ? call.ops : [["r", call.value]];
        this.#value = call.value;
        this.#failed = undefined;
        if (call.retired)
            this.#retired = true;
        if (this.watched)
            for (const op of ops)
                this.#ops.push(op);
        this.#mark();
        if (call.retired)
            this.retiredInBatch();
    }
    /** Marks a change in the running batch: listed once for its frame when watched, its dependents marked. */
    #mark() {
        if (this.watched && this.#listed)
            return;
        this.#listed = this.watched;
        this.changed();
    }
}
//# sourceMappingURL=follow.js.map