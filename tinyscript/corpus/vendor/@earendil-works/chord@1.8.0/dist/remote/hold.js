// A hold arriving on a link and served here (§7, §22, W1): where it goes once the host published (waiting in the
// unbound index until then), why it is unbound (refused: kept in the index while it waits for a name, dependency
// model §1), the object it keeps, the notices of its object's failures and new attempts, the snapshot and subscription
// taken in one synchronous step when a slot of the window is free, and the ops of its members per batch (sent at
// once, or pending while the window is full), each member with its own Delta encoder. Across a reload a bound hold is
// kept while its object shows it live (a restart's open old attempt that binds its version, decision "Reload restarts
// every affected object"), then unbound (`loading` or `failed`, then a fresh `bound`; a `loading` one keeps its calls
// in flight and takes more by its old names); a version no longer bound or a removed type leaves it waiting unbound. A
// hold of an older version follows its object's adapted members (Q10). A bound hold taps its instance's event members
// from the counter value of its `bound` (decision "Events: fire-and-forget members"), until it unbinds. Its calls are
// decoded by what its consumer had applied when it sent them: one binding fence per unacknowledged `bound` (design
// §22; slice 14, where an admission may rebind a hold several times before the first `ack`).
import { grantedAt, grantedMembers, grantIndexes, memberOrder, sortedState, versionAt, } from "../contracts/internal.js";
import { ChordError, isChordError } from "../data/index.js";
import { asChordError } from "../data/internal.js";
import { encoder, PendingOps } from "../delta/index.js";
import { retryWalk, revoked, } from "../host/internal.js";
import { jsonPart, NO_FOLLOW_SET, NO_FRESH, NO_RETIRED, oversized, readUtf8, wireError, } from "../link/internal.js";
import { appended, NO_ITEMS } from "../lists.js";
import { Source } from "../state/internal.js";
import { chordMetrics } from "../telemetry.js";
import { RelayedHold } from "./relay.js";
/** No event taps: a binding without event members, or no longer shown live. */
const NO_TAPS = [];
const PENDING = { kind: "pending" };
const BINDING = { kind: "binding" };
/** No followed member named. */
const NO_NAMES = { names: NO_ITEMS, named: new Set() };
/** A hold whose consumer follows nothing (set number 0): shared, never written. */
const NOTHING_FOLLOWED = { set: NO_FOLLOW_SET, ...NO_NAMES, fresh: undefined };
/**
 * One hold served here: a reference to its object acting as its caller (the hold's principal). While pending, each
 * failure of its object is sent as `failed` (with the rest of its backoff window) and the next attempt as `loading`; a
 * hold that cannot be taken holds nothing: `failed { waiting }` (not served, another version) until a publication
 * re-runs its start, `failed { broken }` (invalid params, a cycle) until a `retry` does. Once live it binds when its
 * link's window has a slot, then sends a part per batch that changed its members (or keeps their ops pending while the
 * window is full), and `gone` when its object ends. It counts as one of the host's references from its arrival to its
 * end, bound or not.
 */
export class Hold {
    id;
    /** Whom the hold acts for: its calls run as it, with its origin's incarnation. */
    caller;
    /** The limits per part of its params and its calls' arguments: its link's, the decoded one smaller when stamped (Q2). */
    limits;
    #provider;
    #state = PENDING;
    /** What it asks for (its params owned), once it started: it is placed again after a reload left it unbound. */
    #request;
    /** The held object, from its binding until the hold is released. */
    #object;
    /**
     * What decodes a call of a consumer that applied everything sent so far: the names of the last `bound`, or the
     * failure it was told since; `undefined` before either.
     */
    #latest;
    /**
     * One fence per `bound` its consumer has not acknowledged, oldest first: A, B, C sent before the first `ack` are two
     * fences, and a call sent between B's and C's application is decoded by B's names. Each goes with the `ack` of
     * its `bound` (`acknowledged`). Made by the first rebinding, dropped with the last fence: most holds bind once.
     */
    #fences;
    /** The members the current batch changed, with their ops, in order. */
    #changes = NO_ITEMS;
    /**
     * The members that failed since the last message that carried this hold, by member in the order they first failed;
     * made by the first (most holds never have one).
     */
    #failed;
    /** The members whose document was retired since the last message that carried this hold (ORed while it waits). */
    #retired = NO_RETIRED;
    #touched = false;
    /** Whether the hold counts as one of the host's references (`host.activity`): from its arrival until it ends. */
    #counted = true;
    /**
     * Its binding's taps on its instance's event members: their events go into the event flush's message; the shared
     * empty list for a binding without event members, and once its object no longer shows it live (state may still
     * follow its instance then).
     */
    #taps = NO_TAPS;
    /** What its consumer follows (ERNDL-1242, `HoldFollows`): the shared `NOTHING_FOLLOWED` for most holds. */
    #follows;
    constructor(id, provider, caller, limits, follows) {
        this.id = id;
        this.#provider = provider;
        this.caller = caller;
        this.limits = limits;
        this.#follows = follows === NO_FOLLOW_SET ? NOTHING_FOLLOWED : { set: follows, ...NO_NAMES, fresh: undefined };
        provider.link.host.count("references", 1);
        provider.link.host.metrics.upDownCounter("chord.holds.active").add(1);
    }
    // Constants of every hold are getters on the class, not fields of each (8 B a field per hold).
    get kind() {
        return "served";
    }
    /** A hold is declared by no object on this host. */
    get dependent() {
        return undefined;
    }
    /** Presence lists show every hold. */
    get listed() {
        return true;
    }
    /** Whether the hold is bound: its members' changes are sent. */
    get bound() {
        return this.#state.kind === "bound";
    }
    /**
     * Whether calls on it reach its object: bound, or by the names it was bound with while it rebinds (after a `loading`
     * unbind: its fresh `bound` not sent yet).
     */
    get callable() {
        return this.#decoding()?.kind === "names";
    }
    /**
     * What a call it does not take is refused with: the failure its consumer was told (the call crossed that `failed` on
     * the wire, and its consumer shows that cause), else `not_ready` (not bound yet).
     */
    get refusal() {
        const state = this.#state;
        if (state.kind === "refused")
            return state.cause.error;
        const decoding = this.#decoding();
        if (decoding?.kind === "refused")
            return decoding.error;
        return new ChordError({ code: "not_ready", message: `hold ${this.id}: not bound yet` });
    }
    /**
     * What a call arriving now is decoded by: what its consumer had applied when it sent it, which is what the oldest
     * `bound` it has not acknowledged replaced (another grant's indexes name other methods), else the latest.
     */
    #decoding() {
        const fences = this.#acknowledge();
        return fences.length > 0 ? fences[0].before : this.#latest;
    }
    /**
     * Its consumer acknowledged one of this host's own messages: the fences that `ack` ends go (and what they keep: a
     * binding's names, a failure). Whether none is left: its provider side asks it no more until it is fenced again.
     */
    acknowledged() {
        return this.#acknowledge().length === 0;
    }
    /**
     * Drops the fences its consumer acknowledged (acks arrive in order: they are the first ones) and returns the rest:
     * a hold keeps one fence per `bound` not acknowledged yet, never one per rebinding of its life.
     */
    #acknowledge() {
        const fences = this.#fences;
        if (fences === undefined)
            return NO_ITEMS;
        while (fences.length > 0 && this.#provider.acknowledged(fences[0].until))
            fences.shift();
        if (fences.length === 0)
            this.#fences = undefined;
        return fences;
    }
    /** Whom it acts for (the unbound index's revocation). */
    get principal() {
        return this.caller.principal;
    }
    /** Its consumer's contract version and fingerprint (its request's): the provider binds them or it waits. */
    get contract() {
        return this.#request;
    }
    /** Whether the hold holds no object: before the publication, or refused (revocation ends it, §4). */
    get unbound() {
        return this.#object === undefined && this.#state.kind !== "released";
    }
    /**
     * Admits the hold: before the host's publication it waits in the unbound index, placed by the publication.
     * Then its params within the link's part limit (`too_large/part`), then relayed (it is replaced by a relayed hold),
     * or served here, its params opened and parsed (a malformed part is a protocol error), its object taken and followed
     * (`moved`) in the turn it arrived. A hold that cannot be served here waits refused (`#refuse`).
     */
    start(request) {
        const { link } = this.#provider;
        if (!link.host.published) {
            this.#state = { kind: "unplaced", request: owned(request) };
            link.host.index(request.type, this, undefined);
            return;
        }
        let served;
        let text;
        try {
            const oversize = oversized(request.params, link.limits.part);
            if (oversize !== undefined)
                throw oversize;
            const placed = link.host.place(request, link, this.caller, link.context);
            if (placed.kind === "path") {
                // Counted where it is served: a relayed hold is not this host's reference.
                this.drop();
                // A message's lists are typed mutable; the hold's is never written.
                const relayed = { ...request, follows: this.#follows.set };
                new RelayedHold(this.id, this.#provider, relayed, this.caller, placed.path).start();
                return;
            }
            let params;
            try {
                // Read as text first (what `parsePart` does): the hold keeps it as its params.
                const json = link.openPart(request.params, this.limits, link.context);
                text = typeof json === "string" ? json : readUtf8(json);
                params = JSON.parse(text);
            }
            catch (error) {
                // Past its limits: the hold's \`too_large/part\`. No JSON: a protocol error, reported, and the link closes.
                if (isChordError(error, "too_large"))
                    throw error;
                link.host.report({ kind: "protocol_error", error });
                link.close();
                return;
            }
            served = link.host.serving(request, params, this.caller.principal, link.context);
        }
        catch (error) {
            this.#refuse(request, { kind: "broken", error: asChordError(error, request.type) });
            return;
        }
        if (served.kind === "waiting") {
            this.#refuse(request, served.cause);
            return;
        }
        const { object } = served;
        const { set } = this.#follows;
        // Most holds follow nothing: no version looked up.
        if (set.members.length > 0) {
            const names = followedNames(versionAt(object.served.contract, request.version), set.members);
            if (names === undefined) {
                this.#protocolError(`follows ${set.members.join(",")}`);
                return;
            }
            this.#follows = { set, ...names, fresh: undefined };
        }
        // Its params as the text they parsed from (strict UTF-8): the same bytes on the wire when it is relayed or placed
        // again, and owned, no view of the message they came in (which the link's buffers may hold). A copy of the bytes
        // kept 232 B per hold for a few bytes of JSON. Its type name and fingerprint are its object's contract's strings
        // where they are equal (the same text: only who owns the memory changes, 64 B per hold), else its own: an object
        // may still have its old contract while a reload publishes a new one (serving checked the new one).
        const { contract } = object.served;
        const { type, fingerprint } = request;
        // Spread as `owned` did: every field of the request it came with, in its order.
        this.#request = {
            ...request,
            type: type === contract.name ? contract.name : type,
            fingerprint: fingerprint === contract.fingerprint ? contract.fingerprint : fingerprint,
            params: text,
        };
        this.#object = object;
        object.hold(this);
        this.moved();
    }
    /**
     * Woken by the unbound index (out of it already): before the publication, placed now; refused `waiting`, its start
     * runs again, announced with `loading` (then `bound` or `failed`).
     */
    wake() {
        const state = this.#state;
        if (state.kind === "unplaced") {
            this.#state = PENDING;
            this.start(state.request);
        }
        else if (state.kind === "refused") {
            this.#restart(state.request);
        }
    }
    /**
     * The object's state changed, or the hold took it: a pending hold binds once its object shows it live (when a slot
     * is free), sends each failure, and announces the attempt after a failure with `loading`. A bound hold (or one whose
     * `bound` waits for a slot) whose object no longer shows it live goes back to pending (slice 7b §6).
     */
    moved() {
        const current = this.#state;
        const object = this.#object;
        if (object === undefined)
            return;
        if (current.kind === "bound" || current.kind === "binding") {
            const shown = this.#shown(object);
            if (shown.kind === "live")
                return;
            // Its instance still changes (a live failure's admitted commits, a restart's old attempt draining): its state
            // follows it on until it stopped (decision "References are the only indirection"); its events stop now, as a
            // reference's do: a binding not shown live gets no event (decision "Events: fire-and-forget members").
            if (current.kind === "bound" && object.attachable === current.instance) {
                this.#untap();
                return;
            }
            this.#unbind(shown.kind === "failed" ? shown.cause : undefined, object);
        }
        this.#pending(object);
    }
    /**
     * What its object shows to its version and fingerprint: `live` also while a restart's open old attempt binds them
     * (decision "Reload restarts every affected object", rule 5).
     */
    #shown(object) {
        const { version, fingerprint } = this.contract;
        return object.stateFor(version, fingerprint);
    }
    /** Member `followed` failed with `error`: its failure waits to be sent, replacing one still waiting. */
    #memberFailed(followed, error) {
        followed.pending?.take();
        // By member, in the order they first failed: a later failure replaces the one waiting in its place (a `Map`
        // keeps a replaced key's position), and none is searched for.
        this.#failed ??= new Map();
        this.#failed.set(followed.index, { member: followed.index, error: wireError(error) });
    }
    /** Member `index` has a value again: a failure of it still waiting to be sent (rare) is not sent. */
    #memberHealed(index) {
        this.#failed?.delete(index);
    }
    /**
     * Its object no longer shows it live (a restart, a live failure): no longer subscribed or waiting for a slot,
     * pending again. With `cause` (a failure, sent by `#pending`, which a consumer applies to a bound hold as a rebinding
     * too, model §5) its calls in flight are rejected with its error, `forbidden/revoked` for a denial (slice 14 §2.2:
     * access withdrawn under a running call). Without (`loading`, which tells the consumer it rebinds) they stay,
     * and calls by the names it was bound with keep arriving (sent before its consumer learnt of the `loading`): each gets
     * exactly one answer from what it waits on, the instance it already runs on (its result, or `released` at the seal)
     * or its object's gate (the new instance's result, its failure, `park_timeout`, its end), design §22.
     */
    #unbind(cause, object) {
        const state = this.#state;
        if (state.kind === "bound")
            this.#unfollow(state);
        this.#changes = NO_ITEMS;
        this.#failed = undefined;
        this.#retired = NO_RETIRED;
        this.#touched = false;
        if (cause !== undefined) {
            const { error } = cause;
            this.#provider.unbound(this, cause.kind === "denied" ? revoked(object.label, error) : error);
            this.#state = PENDING;
            return;
        }
        this.#provider.unbind(this);
        this.#state = PENDING;
        this.#provider.send({ kind: "loading", hold: this.id });
    }
    /**
     * A `retry` message with `hops` left of its budget: the object is asked for an attempt now (it ignores this unless
     * failed; parked, it passes it on, to other hosts with one hop less); a refused hold is started again (a route's
     * `authorize` may admit it now).
     */
    retry({ hops }) {
        const state = this.#state;
        if (state.kind !== "refused") {
            this.#object?.retry(retryWalk(hops - 1));
            return;
        }
        if (state.cause.kind === "waiting")
            this.#provider.link.host.unindex(state.request.type, this);
        this.#restart(state.request);
    }
    /** The pending hold's part of `moved`: binds once live, sends each failure, announces the next attempt. */
    #pending(object) {
        const current = this.#state;
        if (current.kind !== "pending")
            return;
        const state = this.#shown(object);
        if (state.kind === "live") {
            // A member its version has plain that the instance's has followed is waited for (ERNDL-1242): its `bound`
            // carries it; the object tells its holders once it has its first outcome.
            if (!object.hydratedFor(this.contract.version))
                return;
            this.#state = BINDING;
            this.#provider.bind(this, this.#provider.link.context);
        }
        else if (state.kind === "failed") {
            // Each failure and each new cause (a parked object's blocker changed) is a message of its own.
            const { cause, retryAt } = state;
            const retryIn = retryAt === undefined ? {} : { retryIn: Math.max(0, retryAt - Date.now()) };
            const failed = { kind: cause.kind, error: wireError(cause.error) };
            this.#provider.send({ kind: "failed", hold: this.id, cause: failed, ...retryIn });
            // Told a failure, its consumer rejects what it still waits on: calls by the old names are not taken any more.
            // One that still arrives was sent before its consumer learnt of the failure; for a denial that is access
            // withdrawn under the call (`forbidden/revoked`), whether it had reached this host or not.
            const refusal = cause.kind === "denied" ? revoked(object.label, cause.error) : cause.error;
            this.#latest = { kind: "refused", error: refusal };
            this.#state = { kind: "pending", told: cause.error };
        }
        else if (state.kind === "loading" && current.told !== undefined) {
            this.#provider.send({ kind: "loading", hold: this.id });
            this.#state = PENDING;
        }
    }
    /** Starts a refused hold again, announced with `loading`. */
    #restart(request) {
        this.#state = PENDING;
        this.#provider.send({ kind: "loading", hold: this.id });
        this.start(request);
    }
    /** Calls a method of the held object as the hold's caller, its span under `parent` (the call's carrier, extracted). */
    call(method, args, parent, context) {
        return this.#object.callAs(method, args, context, this.caller, this.contract.version, parent);
    }
    /**
     * The method at `index` of the binding's members (while it rebinds, of the names its consumer still has: its object
     * answers by name) and whether its result carries byte segments (its schema has a `bytes()` leaf). Throws on an index
     * outside them (a protocol error); a hold that is not callable has none.
     */
    method(index) {
        const decoding = this.#decoding();
        const bound = decoding?.kind === "names" ? decoding : undefined;
        const name = bound?.names.methods[index];
        if (name === undefined)
            throw new Error(`hold ${this.id}: no method ${index}`);
        return { name, resultBytes: bound.members.methods.get(name).result.bytes };
    }
    /**
     * The hold's binding, sent when a slot is free. The snapshot of every member, as a value or failed, and the
     * subscription are taken in this synchronous step (race 2), so each member's next ops continue exactly from it, and
     * its event members are tapped from the counter value now: it gets only what is emitted after its `bound`. Names
     * travel as indexes into the bound version (2b). Counts one encode (`chord.link.encodes`).
     */
    boundEntry(context) {
        const object = this.#object;
        // It binds the instance its object shows it (`#shown` live): the live one, or a restart's open old attempt; the
        // object tells its holds at that attempt's seal (`moved`), so a hold waiting for a slot never binds it later.
        const instance = object.instance;
        const { contract } = instance.served;
        const state = this.#bindTo(instance);
        const members = [];
        // Followed members whose value is past the link's limits: dropped from the binding in one pass at the end.
        let oversized;
        const failed = [];
        const { version } = this.contract;
        const at = state.version;
        const names = state.names.state;
        for (let index = 0; index < names.length; index++) {
            const member = names[index];
            const followedMember = at.followed.has(member);
            // A followed member its consumer does not follow is neither subscribed nor sent (ERNDL-1242).
            if (followedMember && !this.#follows.named.has(member))
                continue;
            const source = this.#sourceOf(object, member);
            // A followed member is subscribed first: it has a value only while followed (a paused list runs again).
            const followed = followedMember ? this.#follow(state, index, source) : undefined;
            let value;
            if (followed !== undefined) {
                // A followed member's start tells none from a failure: none yet (a reader runs now), its first frame or
                // failure goes as a fresh start.
                const start = followed.source instanceof Source ? followed.source.start() : undefined;
                if (start?.kind === "none") {
                    this.#markFresh(followed);
                    continue;
                }
                if (start?.kind === "failed") {
                    // It is followed already: it recovers with a root replacement.
                    failed.push({ member: index, error: wireError(start.error) });
                    continue;
                }
                value = start === undefined ? source.value : start.value;
            }
            else {
                try {
                    value = source.value;
                }
                catch (error) {
                    // A failed member (a derive whose compute throws; a member its version has plain, its hold waited for
                    // to have an outcome) is followed: it recovers with a root replacement.
                    failed.push({ member: index, error: wireError(error) });
                    if (source instanceof Source)
                        this.#follow(state, index, source);
                    continue;
                }
            }
            try {
                members.push({ member: index, value: this.#provider.link.part(jsonPart(value), context) });
            }
            catch (error) {
                // A value past the link's limits: failed for this hold, which takes no more of it.
                failed.push({ member: index, error: wireError(error) });
                if (followed !== undefined) {
                    this.#dropFollowed(followed);
                    oversized ??= new Set();
                    oversized.add(followed);
                }
                continue;
            }
            // A constant never changes: nothing to follow.
            if (followed === undefined && source instanceof Source)
                this.#follow(state, index, source);
        }
        if (oversized !== undefined) {
            const dropped = oversized;
            state.followed = state.followed.filter((followed) => !dropped.has(followed));
        }
        // A binding without event members taps nothing (no cost per binding for contracts without events).
        if (state.names.events.length > 0)
            this.#tapEvents(state, instance, version);
        this.#changes = NO_ITEMS;
        this.#failed = undefined;
        this.#retired = NO_RETIRED;
        chordMetrics(context.telemetry.metrics).counter("chord.link.encodes").add(1);
        const granted = grantIndexes(contract, version, instance.granted);
        const follows = this.#follows.set.n;
        // After no follow set (most holds): no number at all, as before followed members.
        return follows === 0
            ? { hold: this.id, granted, members, failed }
            : { hold: this.id, granted, members, failed, follows };
    }
    /**
     * This batch's entry of the `state` message: the members it changed with their ops, each encoded once with its
     * member's encoder, and the members that failed; resets both. Counts one encode per hold (`chord.link.encodes`).
     */
    entry(context) {
        const { link } = this.#provider;
        const members = this.#take().map(([followed, ops]) => ({
            member: followed.index,
            ops: link.part(jsonPart(followed.encoder.encode(ops)), context),
        }));
        return this.#entry(members, context);
    }
    /**
     * Its consumer follows `members` now, its follow set numbered `n` (a `follow` message, ERNDL-1242): kept; once its
     * object is known the set is checked where it arrives (an index naming no followed member of the hold's version is
     * a protocol error: reported, and the link closes) and its object counts the change. On a bound hold each followed
     * member it follows now and did not is subscribed and starts fresh (its value as `[["r", value]]` when it has one,
     * else its first frame, echoing `n`), and each it no longer follows is unsubscribed, with whatever of it waited to be
     * sent and its encoder. Before its object is known (unplaced, refused) its start checks the set.
     */
    follow(members, n) {
        // A message's lists are typed mutable; this one is never written.
        const set = { members: members, n };
        const { fresh } = this.#follows;
        const object = this.#object;
        if (object === undefined) {
            this.#follows = { set, ...NO_NAMES, fresh };
            return;
        }
        const follows = followedNames(versionAt(object.served.contract, this.contract.version), members);
        if (follows === undefined) {
            this.#protocolError(`follows ${members.join(",")}`);
            return;
        }
        const before = this.#follows;
        this.#follows = { set, ...follows, fresh };
        for (const member of before.names)
            if (!follows.named.has(member))
                object.memberFollowed(member, false);
        for (const member of follows.names)
            if (!before.named.has(member))
                object.memberFollowed(member, true);
        const state = this.#state;
        if (state.kind === "bound")
            this.#refollow(state, object);
    }
    /**
     * A bound hold follows what its consumer follows now: each member no longer followed is unsubscribed, each newly
     * followed one starts fresh, in a batch (the fresh values leave in one `state` message at its end).
     */
    #refollow(state, object) {
        const at = state.version;
        const names = state.names.state;
        const { named } = this.#follows;
        // One pass over what it subscribes: kept, or stopped (with whatever of it waited); then one over the names.
        const kept = [];
        const subscribed = new Set();
        let stopped;
        for (const followed of state.followed) {
            const member = names[followed.index];
            if (!at.followed.has(member) || named.has(member)) {
                kept.push(followed);
                subscribed.add(followed.index);
                continue;
            }
            this.#dropFollowed(followed);
            stopped ??= new Set();
            stopped.add(followed.index);
        }
        if (stopped !== undefined) {
            state.followed = kept;
            const gone = stopped;
            if (this.#retired.length > 0)
                this.#retired = this.#retired.filter((index) => !gone.has(index));
        }
        const { link } = this.#provider;
        link.host.batch.within(() => {
            for (let index = 0; index < names.length; index++) {
                const member = names[index];
                if (!named.has(member) || subscribed.has(index))
                    continue;
                this.#startFollowing(state, index, this.#sourceOf(object, member));
            }
        }, link.context);
    }
    /** Wire input it cannot take (`what` of its follow set): a protocol error, reported, and its link closes. */
    #protocolError(what) {
        const { link } = this.#provider;
        link.host.report({ kind: "protocol_error", error: new Error(`hold ${this.id}: ${what}: no followed member`) });
        link.close();
    }
    /** The source a hold of its version reads for `member`: an older version's is its instance's mapping (Q10). */
    #sourceOf(object, member) {
        const { version } = this.contract;
        return version === object.served.contract.version
            ? object.stateMembers.get(member)
            : object.liveMember(member, version);
    }
    /**
     * Starts following member `index` of a bound hold fresh: subscribed (a paused reader runs), its value queued as
     * `[["r", value]]` when it has one, its failure when it fails, else nothing until its first frame; the entry that
     * carries it lists it as fresh.
     */
    #startFollowing(state, index, source) {
        const followed = this.#follow(state, index, source);
        this.#markFresh(followed);
        const start = startOf(source);
        if (start.kind === "value") {
            this.advanced(followed, { kind: "value", value: start.value, ops: [["r", start.value]], retired: false });
        }
        else if (start.kind === "failed") {
            this.advanced(followed, { kind: "failed", error: start.error });
        }
    }
    /**
     * Stops following `followed`: unsubscribed, its waiting fresh start and failure dropped (its ops pending for a slot go
     * with it once its caller drops it from the binding; a `follow` arrives outside any batch, so the batch's own changes
     * are empty).
     */
    #dropFollowed(followed) {
        if (followed.source instanceof Source)
            followed.source.unsubscribe(followed);
        this.#follows.fresh?.delete(followed);
        this.#memberHealed(followed.index);
    }
    /**
     * `followed` starts fresh, for the follow set applied last: the next entry that carries it says so. Only a followed
     * member its consumer follows starts fresh, so the hold has follows of its own (never `NOTHING_FOLLOWED`).
     */
    #markFresh(followed) {
        const follows = this.#follows;
        follows.fresh ??= new Map();
        follows.fresh.set(followed, follows.set.n);
    }
    /** The window is full: this batch's ops join the members' pending queues (raw, never mutated). */
    queue() {
        for (const [followed, ops] of this.#take()) {
            followed.pending ??= new PendingOps();
            followed.pending.push(ops);
        }
    }
    /**
     * The entry of a freed slot's `state` message: each member's pending ops encoded once, or `[["r", value]]` after an
     * overflow, all reflecting the latest commit; and the members that failed meanwhile. Counts one encode per hold.
     */
    pendingEntry(context) {
        const { link } = this.#provider;
        const members = [];
        // Only a bound hold has pending ops.
        for (const followed of this.#state.followed) {
            const { index, source, pending } = followed;
            if (pending === undefined || pending.size === 0)
                continue;
            const taken = pending.take();
            const ops = taken.kind === "replace" ? [["r", source.value]] : taken.ops;
            if (ops.length > 0) {
                members.push({ member: index, ops: link.part(jsonPart(followed.encoder.encode(ops)), context) });
            }
        }
        return this.#entry(members, context);
    }
    /** The consumer released the hold, or its link closed: its waits stop and its object loses this reference. */
    release() {
        this.drop();
        this.#object?.unhold(this);
        this.#object = undefined;
    }
    /** Ends the hold without releasing its object (the host closes and ends its objects itself). */
    drop() {
        const state = this.#state;
        const { host } = this.#provider.link;
        if (state.kind === "bound") {
            this.#unfollow(state);
        }
        else if (state.kind === "unplaced" || (state.kind === "refused" && state.cause.kind === "waiting")) {
            host.unindex(state.request.type, this);
        }
        this.#state = { kind: "released" };
        if (this.#counted) {
            host.count("references", -1);
            host.metrics.upDownCounter("chord.holds.active").add(-1);
        }
        this.#counted = false;
    }
    /**
     * The object ended while held (revocation; a reload, slice 7b), or the hold was revoked (or its host closed) while it
     * held no object: the hold sends `gone` with `error`.
     */
    end(error) {
        if (this.#state.kind === "released")
            return;
        this.#provider.forget(this, error);
        this.drop();
        this.#object = undefined;
        this.#provider.send({ kind: "gone", hold: this.id, error: wireError(error) });
    }
    /**
     * The binding: the members its caller was granted and their names at the hold's version, with no member followed yet.
     * What its consumer's calls were decoded by so far is fenced until it acknowledged this `bound`, the next of this
     * host's own messages.
     */
    #bindTo(instance) {
        const { contract } = instance.served;
        const version = versionAt(contract, this.contract.version);
        // Its version's names (an older consumer's: a given member removed since included), as its `bound` grants them.
        const members = grantedMembers(version, grantedAt(contract, this.contract.version, instance.granted));
        const names = memberOrder(members);
        const state = { kind: "bound", version, members, names, followed: NO_ITEMS, instance };
        const latest = this.#latest;
        if (latest !== undefined) {
            this.#fences ??= [];
            this.#fences.push({ until: this.#provider.nextOwn, before: latest });
            this.#provider.fenced(this);
        }
        this.#latest = { kind: "names", members, names };
        this.#state = state;
        return state;
    }
    /** Stops following every member of its binding `state`, and its event members. */
    #unfollow(state) {
        unfollow(state);
        // The shared `NOTHING_FOLLOWED` never has fresh members: nothing is written to it.
        if (this.#follows.fresh !== undefined)
            this.#follows.fresh = undefined;
        this.#untap();
    }
    /** The followed members its consumer follows now (ERNDL-1242), as its object counts them. */
    followedMembers() {
        return this.#follows.names;
    }
    /** Stops its event members (its state may still follow its instance). */
    #untap() {
        if (this.#taps === NO_TAPS)
            return;
        for (const [node, tap] of this.#taps)
            node.untap(tap);
        this.#taps = NO_TAPS;
    }
    /** Taps the event members of binding `state` (it has some) on `instance` at `version`, from the counter now. */
    #tapEvents(state, instance, version) {
        const names = state.names.events;
        const boundAt = this.#provider.link.host.events.counter;
        const taps = [];
        for (const [index, member] of names.entries()) {
            const node = instance.eventNode(member, version);
            if (node === undefined)
                continue;
            const tap = {
                boundAt,
                deliver: (entry, flush) => this.#provider.queueEvent(this.id, index, entry, flush),
            };
            node.tap(tap);
            taps.push([node, tap]);
        }
        this.#taps = taps;
    }
    /** A hold over a link follows its object's instances in `moved` (a fresh `bound` for a new one). */
    retarget() { }
    /** A hold over a link holds a remote object, which has no `queries` member: no reader of its named queries to tell. */
    queriesChanged() { }
    /** It moves nothing in `retarget`. */
    get following() {
        return false;
    }
    /**
     * Its object left it (slice 7b §6): its type was removed (`not_served`) or its provider no longer binds the hold's
     * version (`version`): no longer subscribed, its calls in flight rejected, it waits refused with `removal.cause` in
     * the host's index (a publication starts it again) and the consumer is sent `failed`, which unbinds a bound hold.
     */
    removed(removal) {
        const state = this.#state;
        if (state.kind === "released" || this.#object === undefined)
            return;
        if (state.kind === "bound")
            this.#unfollow(state);
        this.#changes = NO_ITEMS;
        this.#failed = undefined;
        this.#retired = NO_RETIRED;
        this.#touched = false;
        this.#provider.unbound(this, removal.cause.error);
        this.#object = undefined;
        this.#refuse(this.contract, removal.cause);
    }
    /**
     * Follows member `index` from its snapshot on (a failed one too: it may recover in this hold): its own encoder and
     * pending queue, and a subscription feeding its calls into this hold's batch. Failures fold per member: a failure
     * drops what was pending for it and replaces a failure not sent yet (one at most per member, however long the
     * consumer stalls); the value after it (a root replacement) replaces the failure. A retirement waits for a value.
     */
    #follow(state, index, source) {
        const followed = new Followed(this, index, source);
        // A constant never changes: nothing to subscribe to.
        if (source instanceof Source)
            source.subscribe(followed);
        state.followed = appended(state.followed, followed);
        return followed;
    }
    /** A call of followed member `followed`'s source (its subscription): fed into this hold's batch (`#follow`). */
    advanced(followed, call) {
        this.#touch();
        if (call.kind === "failed") {
            this.#memberFailed(followed, call.error);
            return;
        }
        const { index } = followed;
        this.#memberHealed(index);
        const { ops, retired } = call;
        // A retired derive's frame may carry no ops (rule 21): only the flag travels.
        if (ops.length > 0)
            this.#changes = appended(this.#changes, [followed, ops]);
        // A new list per retirement (rare): the shared empty one is never written to.
        if (retired && !this.#retired.includes(index))
            this.#retired = [...this.#retired, index];
    }
    /** Takes the current batch's changes; the hold is untouched again. */
    #take() {
        const changes = this.#changes;
        this.#changes = NO_ITEMS;
        this.#touched = false;
        return changes;
    }
    /** A state entry with `members` and the failures and retirements since the last one; counts one encode. */
    #entry(members, context) {
        // A message's lists are its own (`Message` types them mutable): a fresh list, of the failures in the order they
        // first failed.
        const failures = this.#failed;
        const failed = failures === undefined ? [] : [...failures.values()];
        const waiting = this.#follows.fresh;
        const fresh = waiting === undefined || waiting.size === 0 ? NO_FRESH : this.#takeFresh(waiting, members, failed);
        let retired = this.#retired;
        this.#failed = undefined;
        this.#retired = NO_RETIRED;
        if (retired.length > 0 && failures !== undefined && failures.size > 0) {
            // A failed member's retirement travels with its next value, never with its failure.
            const kept = retired.filter((index) => failures.has(index));
            if (kept.length > 0) {
                this.#retired = kept;
                retired = retired.filter((index) => !failures.has(index));
            }
        }
        chordMetrics(context.telemetry.metrics).counter("chord.link.encodes").add(1);
        return { hold: this.id, members, failed, retired, fresh };
    }
    /**
     * The fresh members this entry carries (their ops or failure), each with the number of the follow set that started
     * it: listed, and fresh no more.
     */
    #takeFresh(waiting, members, failed) {
        // The members this entry carries, indexed once: O(members + waiting), never a search per waiting member.
        const carried = new Set();
        for (const { member } of members)
            carried.add(member);
        for (const { member } of failed)
            carried.add(member);
        const fresh = [];
        for (const [followed, n] of waiting) {
            if (!carried.has(followed.index))
                continue;
            fresh.push({ member: followed.index, n });
            waiting.delete(followed);
        }
        return fresh.length === 0 ? NO_FRESH : fresh;
    }
    #touch() {
        if (this.#touched)
            return;
        this.#touched = true;
        this.#provider.touched(this);
    }
    /**
     * Refuses the hold with `cause`, holding nothing: it keeps `request`, indexed under its type while `waiting` (a
     * publication starts it again), for a `retry` otherwise.
     */
    #refuse(request, cause) {
        this.#state = { kind: "refused", request: owned(request), cause };
        this.#latest = { kind: "refused", error: cause.error };
        if (cause.kind === "waiting")
            this.#provider.link.host.index(request.type, this, cause);
        this.#provider.send({
            kind: "failed",
            hold: this.id,
            cause: { kind: cause.kind, error: wireError(cause.error) },
        });
    }
}
/** Stops following every member of a bound hold. */
function unfollow(state) {
    for (const followed of state.followed)
        if (followed.source instanceof Source)
            followed.source.unsubscribe(followed);
}
/**
 * A state member a bound hold follows: its index in the bound version, its source, and the subscriber of its source
 * itself (its calls go to its hold: `Hold.advanced`); its own encoder (R1, path interning) and the ops waiting for a
 * slot of the window, each made by its first use (a fresh encoder has no state; most members never wait). A followed
 * member cost a subscriber record with three closures, an encoder (a set and a map) and a queue up front, about 0.5 KiB.
 */
class Followed {
    index;
    /** Its source (subscribed when it changes, a constant's never). */
    source;
    /** The ops waiting for a slot of the window, once some waited. */
    pending;
    #hold;
    #encoder;
    constructor(hold, index, source) {
        this.#hold = hold;
        this.index = index;
        this.source = source;
    }
    /** Its encoder, made by its first encode. */
    get encoder() {
        this.#encoder ??= encoder();
        return this.#encoder;
    }
    advance(call) {
        this.#hold.advanced(this, call);
    }
    /** The member's source ended with its object, which ends this hold. */
    end() { }
    endAfterDelivery() { }
}
/**
 * The followed members `indexes` name (ERNDL-1242: into `version`'s sorted state members, grantable ones included),
 * each once, as a list and a set; `undefined` when one names no followed member (wire input: its caller's protocol
 * error).
 */
function followedNames(version, indexes) {
    if (indexes.length === 0)
        return NO_NAMES;
    const names = sortedState(version);
    const named = new Set();
    for (const index of indexes) {
        const member = names[index];
        if (member === undefined || !version.followed.has(member))
            return undefined;
        named.add(member);
    }
    return { names: [...named], named };
}
/** What a hold takes of `source` (a constant's value at once). */
function startOf(source) {
    return source instanceof Source ? source.start() : { kind: "value", value: source.value };
}
/** `request` with its params owned, not a view of the message they came in (which the link's buffers may hold). */
function owned(request) {
    const { params } = request;
    return typeof params === "string" ? request : { ...request, params: params.slice() };
}
const NOBODY = {};
/**
 * The fields of a `hold` message naming whom it acts for (`caller`): sent only on a route link, whose child honours
 * them (§4); none elsewhere.
 */
export function actingFor(link, { principal, incarnation }) {
    return link.role === "route" && principal !== undefined ? { principal, incarnation } : NOBODY;
}
//# sourceMappingURL=hold.js.map