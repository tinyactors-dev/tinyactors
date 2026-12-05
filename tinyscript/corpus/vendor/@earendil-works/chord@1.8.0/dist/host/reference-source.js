// A reference's member as consumers follow it (decision "References are the only indirection", §7): a consumer's
// watches and derives over `ref.member` (or a key of a keyed member) attach here, and this passes them straight through
// to the object instance's own document or derive (its watches and subscribers subscribe there: no extra hop on
// commits, the commit's value and ops by reference). When the reference's target moves to a new instance (or a new
// object of its identity), it moves them and sends one frame, a diff from the last value; while it points at nothing it
// keeps the last value (a pointer, no copy), with one `failed` call when its target failed (none while it loads).
import { BACKGROUND_CONTEXT } from "../context/index.js";
import { ChordError } from "../data/index.js";
import { diffRevisions } from "../delta/index.js";
import { handedOut, NONE_START, notReady, Source, } from "../state/internal.js";
import { Watch } from "../watch.js";
/** Never had a value, or (a followed member nothing follows) has none now. */
const UNBOUND = { kind: "unbound" };
const ENDED = { kind: "ended" };
/** No failure told: a held value's `failure` while its target loads. */
const NO_FAILURE = undefined;
/** What its watches had before a move: a failure they were told. */
const TOLD = Symbol("told");
/** What its watches had before a move: no value and no failure (they wait for a first outcome). */
const NOTHING = Symbol("nothing");
/** What `#keep` keeps of a followed member nothing follows: nothing (ERNDL-1242). */
const NOTHING_KEPT = NONE_START;
/**
 * One member (or key) of one reference. Bound, it is a dependent of the instance's member (its own dependents are
 * marked with it); its watches and subscribers subscribe to that member itself, so the member's frames reach them as
 * they are, and a derive member stays lazy while nothing follows it; holding or moving moves them.
 */
export class ReferenceSource extends Source {
    #state = UNBOUND;
    /**
     * Its watches and subscribers, each subscribed to the bound member while bound; held, they get nothing. Made by the
     * first.
     */
    #passed;
    /** What its watches had at a re-bind (`Shown`), until the re-bind's frame. */
    #framed;
    /** Its reference: what a read throws while it never had a value (its failure, `not_ready`, or `released`). */
    #owner;
    /**
     * While its reference has not seen the member (it joined a shared remote object and no value arrived since: decision
     * "References share one wire hold"), what tells whether it has now; the member's failure then shows no last value.
     */
    #unseen;
    /**
     * Its member and reference when that member is followed (ERNDL-1242): it has a value only while something follows it
     * here, and keeps no last value otherwise; `undefined` for a plain member or a key.
     */
    #followed;
    constructor(batch, owner, followed) {
        super(batch);
        this.#owner = owner;
        this.#followed = followed;
    }
    /** Whether its member is followed and nothing follows it here: it has no value then (reads throw `not_ready`). */
    get #asleep() {
        return this.#followed !== undefined && this.followers === 0;
    }
    /** What a read of a followed member nothing follows throws. */
    #notFollowed() {
        const message = `${this.#followed.member}: a followed member has a value only while something follows it`;
        return new ChordError({ code: "not_ready", message });
    }
    /**
     * Something follows it now: the member it is bound to too, and its reference tells its object of a followed one,
     * which has a value from now on (its dependents are marked: a derive that found none computes again).
     */
    followed() {
        const state = this.#state;
        if (state.kind === "ended")
            return;
        if (state.kind === "bound" && state.source instanceof Source)
            state.source.follow();
        const followed = this.#followed;
        if (followed === undefined)
            return;
        followed.reference.memberFollowed(followed.member, true);
        this.#availabilityChanged();
    }
    /**
     * Nothing follows it: it lets go of the member it is bound to; a followed member also of its last value (it has none
     * while unfollowed, and its dependents are marked), and its reference tells its object.
     */
    unfollowed() {
        const state = this.#state;
        if (state.kind === "ended")
            return;
        if (state.kind === "bound" && state.source instanceof Source)
            state.source.unfollow();
        const followed = this.#followed;
        if (followed === undefined)
            return;
        // Its last value goes; a failure stays (a member its binding lacks still lacks it when followed again).
        if (state.kind === "held")
            this.#state = UNBOUND;
        else if (state.kind === "failed" && state.last !== undefined)
            this.#state = { ...state, last: undefined };
        followed.reference.memberFollowed(followed.member, false);
        this.#availabilityChanged();
    }
    /**
     * A followed member got or lost its value by its followers alone (nothing it reads changed): its dependents are
     * marked, in a batch of their own as a reader's pause is, so a derive over it never keeps what it found before.
     */
    #availabilityChanged() {
        if (this.dependents.size > 0)
            this.batch.within(() => this.dependents.invalidate(), BACKGROUND_CONTEXT);
    }
    /** Whether it is a followed member's source (the list rule stops at one: a plain member may not reach it). */
    get followedMember() {
        return this.#followed;
    }
    /**
     * Its reference has not seen the member until `seen` says so: until then a failure of the member it follows shows
     * no last value (as a fresh failed snapshot), in reads, watches, holds and vanishings alike.
     */
    unseen(seen) {
        this.#unseen = seen;
    }
    /** Whether it never had a value (a watch waits for its reference's values first). */
    get unbound() {
        return this.#state.kind === "unbound";
    }
    get value() {
        const state = this.#state;
        if (this.#asleep && state.kind !== "ended")
            throw this.#notFollowed();
        switch (state.kind) {
            case "bound":
                return state.source.value;
            case "held":
                // A derive over a failed reference's member computes on its last value too (owner, G2: A).
                return state.value;
            case "unbound":
                throw this.#owner.none();
            default:
                throw state.error;
        }
    }
    /**
     * What a new watch starts at: the bound member's start, the held value (after its failure), or the failure; `none`
     * while a followed member nothing follows, or before its reference's first value.
     */
    start() {
        const state = this.#state;
        if (this.#asleep && state.kind !== "ended")
            return NONE_START;
        switch (state.kind) {
            case "bound":
                return this.#startOf(state.source);
            case "held":
                return state.failure === NO_FAILURE
                    ? { kind: "value", value: state.value }
                    : { kind: "failed", error: state.failure, last: state.value };
            case "failed":
                return state;
            case "unbound": {
                // Its reference's own state says why: not live yet (none) or failed before its first value.
                const error = this.#owner.none();
                return notReady(error) ? NONE_START : { kind: "failed", error, last: undefined };
            }
            case "ended":
                return { kind: "failed", error: state.error, last: undefined };
        }
    }
    /**
     * A watch subscribed to the bound member itself (as `Source.openWatch` starts one: on a failed member at its last
     * good value, the failure first).
     */
    openWatch(context) {
        this.batch.assertOutside("watch");
        // Followed while the watch is made, until it follows itself: a followed member has a value only then
        // (`openWhenValued` made sure it has one), and a derive behind it stays computed.
        this.follow();
        let watch;
        let start;
        try {
            start = this.start();
            if (start.kind === "none")
                throw this.unreadable();
            if (start.kind === "failed" && start.last === undefined)
                throw start.error;
            const value = start.kind === "value" ? start.value : start.last;
            watch = new Watch(value, () => this.unsubscribe(watch), this.batch.reportListener);
            this.subscribe(watch);
        }
        finally {
            this.unfollow();
        }
        if (context.abortSignal !== undefined)
            watch.observeAbort(context.abortSignal);
        if (start.kind === "failed")
            watch.fail(handedOut(start.error), context);
        return watch;
    }
    /** Whether anything follows it: a watch, a subscriber or a derive (moving or ending it then needs a batch). */
    get inUse() {
        return this.watched || this.dependents.size > 0;
    }
    /** Whether a watch or a subscriber follows it (through the bound member). */
    get watched() {
        return (this.#passed?.size ?? 0) > 0;
    }
    /** Feeds `subscriber` the bound member's frames (it subscribes there) and the moves' frames. */
    subscribe(subscriber) {
        this.#passed ??= new Set();
        if (this.#passed.has(subscriber))
            return;
        this.#passed.add(subscriber);
        const state = this.#state;
        if (state.kind === "bound" && state.source instanceof Source)
            state.source.subscribe(subscriber);
        this.follow();
    }
    /** As `Source.unsubscribe`. */
    unsubscribe(subscriber) {
        if (this.#passed?.delete(subscriber) !== true)
            return;
        const state = this.#state;
        if (state.kind === "bound" && state.source instanceof Source)
            state.source.unsubscribe(subscriber);
        this.unfollow();
    }
    /** The bound member changed: its dependents are marked (its frames reach the subscribers directly). */
    invalidate() {
        this.dependents.invalidate();
    }
    /** The bound member's document was retired: its dependents carry the flag on. */
    sourceRetired(visited) {
        this.dependents.sourceRetired(visited);
    }
    /**
     * Follows `source`, an instance's member, inside a batch: watches get one frame from the last value (a full one
     * after a failure); derives downstream are marked and recompute, a failed one included (self-healing).
     */
    bind(source) {
        const state = this.#state;
        if (state.kind === "ended" || (state.kind === "bound" && state.source === source))
            return;
        this.#leave();
        if (this.watched)
            this.#framed = { shown: this.#shown() };
        this.#state = { kind: "bound", source };
        this.#hook(source);
        // Marks the derives downstream: a failed one recomputes too (self-healing).
        this.changed();
    }
    /** Its target loads (a restart, a retry, a new object not live yet): it keeps its last value, and tells nothing. */
    hold() {
        const state = this.#state;
        if (state.kind === "held") {
            // Its watches had the failure: the next value stays whole (`told`).
            if (state.failure !== NO_FAILURE)
                this.#state = { ...state, failure: NO_FAILURE };
            return;
        }
        if (state.kind === "bound")
            this.#keep(NO_FAILURE);
    }
    /**
     * Its target failed (`error`: its cause's, a refused version's, a removed type's), inside a batch: it keeps its last
     * value, its watches and subscribers get one failure call (once per failure) and stay open.
     */
    fail(error, context) {
        // Kept: its stack made text now, so it keeps none of the failed instance's frames.
        handedOut(error);
        const state = this.#state;
        if (state.kind === "held") {
            if (state.failure !== NO_FAILURE)
                return;
            this.#state = { kind: "held", value: state.value, failure: error, told: true };
        }
        else if (state.kind === "bound") {
            if (!this.#keep(error))
                return;
        }
        else {
            return;
        }
        this.#call({ kind: "failed", error }, context);
    }
    /**
     * Its target's live instance lacks the member (not granted), inside a batch: reads throw `error`; watches and
     * subscribers get one failure call and stay open (a later instance may bring the member back, as `[["r",
     * value]]`).
     */
    vanish(error, context) {
        const state = this.#state;
        if (state.kind === "ended")
            return;
        this.#failWith(error, state.kind === "unbound" ? undefined : this.#lastGood(), context);
    }
    /**
     * An admission refused its reference's caller (slice 14 §2.2), inside a batch: it keeps no value (reads throw
     * `error`, a watch opened now has nothing to start at); watches and subscribers get one failure call per denial and
     * stay open, and derives over it fail until the next allow brings a value (`[["r", value]]`). What application code
     * already took from it stays with that code.
     */
    deny(error, context) {
        const state = this.#state;
        if (state.kind === "ended" || (state.kind === "failed" && state.error === error))
            return;
        this.#failWith(error, undefined, context);
    }
    /** Fails with `error`, keeping `last` as its last good value: one failure call, and its dependents marked. */
    #failWith(error, last, context) {
        this.#leave();
        this.#state = { kind: "failed", error: handedOut(error), last };
        this.#call({ kind: "failed", error }, context);
        this.changed();
    }
    /**
     * Its reference ended, inside a batch: reads throw `error`, watches end `ended`, and derives over it are marked
     * (their next read throws it, no cached value stays).
     */
    end(error) {
        this.#leave();
        // Ended first: whatever stops following it now changes nothing (its reference told its object it left).
        this.#state = { kind: "ended", error };
        this.#framed = undefined;
        // A copy: an ending watch unsubscribes itself.
        const passed = this.#passed;
        this.#passed = undefined;
        if (passed !== undefined)
            for (const subscriber of [...passed])
                subscriber.end(ENDED);
        this.dependents.invalidate();
    }
    /**
     * Delivers a move's frame: the diff from the watches' value to the new member's; a failure unless they were told one
     * already (a first one reaches watches waiting for a first outcome, ERNDL-1242); nothing while the new member has
     * none.
     */
    deliver(context) {
        const framed = this.#framed;
        this.#framed = undefined;
        if (framed === undefined)
            return;
        const start = this.start();
        if (start.kind === "none")
            return;
        const before = framed.shown;
        if (start.kind === "failed") {
            if (before !== TOLD)
                this.#call({ kind: "failed", error: handedOut(start.error) }, context);
            return;
        }
        const after = start.value;
        if (after === before)
            return;
        // After a failure or with no value framed: whole, even when unchanged.
        const ops = before === TOLD || before === NOTHING ? [["r", after]] : diffRevisions(before, after);
        if (ops.length > 0)
            this.#call({ kind: "value", value: after, ops, retired: false }, context);
    }
    /**
     * Stops following the bound member and keeps its value (`failure`: the failure it is held with); a member whose value
     * throws becomes failed, one with none yet (a followed member nothing follows, or one not run yet) keeps nothing.
     * Whether it holds a value.
     */
    #keep(failure) {
        const state = this.#state;
        const start = this.#asleep ? NOTHING_KEPT : this.#startOf(state.source);
        this.#leave();
        switch (start.kind) {
            case "value":
                this.#state = { kind: "held", value: start.value, failure, told: failure !== NO_FAILURE };
                return true;
            case "failed":
                this.#state = { kind: "failed", error: handedOut(start.error), last: start.last };
                return false;
            case "none":
                this.#state = UNBOUND;
                return false;
        }
    }
    /**
     * What the member it follows starts at: its value, its failure with its last good value (none while its reference
     * has not seen the member: `unseen`; seen once, it stays seen), or none.
     */
    #startOf(source) {
        if (!(source instanceof Source))
            return { kind: "value", value: source.value };
        const start = source.start();
        if (start.kind !== "failed" || this.#unseen === undefined)
            return start;
        if (!this.#unseen())
            return { kind: "failed", error: start.error, last: undefined };
        this.#unseen = undefined;
        return start;
    }
    /** A call of its own (a move's frame, a failure) to its watches and subscribers. */
    #call(call, context) {
        if (this.#passed !== undefined)
            for (const subscriber of this.#passed)
                subscriber.advance(call, context);
    }
    /**
     * What its watches have before a move: its value; `TOLD` when they had a failure since it, `NOTHING` when they had
     * neither (their next value is whole, `[["r", value]]`, even when unchanged).
     */
    #shown() {
        const state = this.#state;
        if (state.kind === "held" && state.told)
            return TOLD;
        const start = this.start();
        return start.kind === "value" ? start.value : start.kind === "failed" ? TOLD : NOTHING;
    }
    /** Its last good value, which watches opened while it is failed start at; `undefined` when it never had one. */
    #lastGood() {
        const start = this.start();
        return start.kind === "value" ? start.value : start.kind === "failed" ? start.last : undefined;
    }
    /** Starts reading `source`: its changes mark this source's dependents, its frames reach the subscribers. */
    #hook(source) {
        if (!(source instanceof Source))
            return;
        source.dependents.add(this);
        if (this.#passed !== undefined)
            for (const subscriber of this.#passed)
                source.subscribe(subscriber);
        if (this.followers > 0)
            source.follow();
    }
    /** Stops following the bound source, when bound: no more marks or frames from it. */
    #leave() {
        const state = this.#state;
        if (state.kind !== "bound")
            return;
        const { source } = state;
        if (!(source instanceof Source))
            return;
        source.dependents.delete(this);
        if (this.#passed !== undefined)
            for (const subscriber of this.#passed)
                source.unsubscribe(subscriber);
        if (this.followers > 0)
            source.unfollow();
    }
}
//# sourceMappingURL=reference-source.js.map