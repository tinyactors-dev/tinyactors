// References (§7): what `get` and `hold` return, a plain object built from the contract's members, and its binding to
// the object: counted as a reference, it follows the object's state, parks calls while loading, keeps the
// per-reference watches and event subscriptions and is released once. A binding whose object a reload removed, or
// whose version it no longer binds, waits unbound and binds again (slice 7b §6); one of an older version reads adapted
// members (Q10).
import { BACKGROUND_CONTEXT } from "../context/index.js";
import { currentVersion, grantedMembers, keyOfAddress, NO_GRANTS, takesNoArgs, } from "../contracts/internal.js";
import { ChordError } from "../data/index.js";
import { invalid, sameCause, stackless } from "../data/internal.js";
import { Keyed, Singleton } from "../documents/internal.js";
import { RETRY_HOPS } from "../link/internal.js";
import { appended, NO_ITEMS } from "../lists.js";
import { SmallSet } from "../small-set.js";
import { Constant, openWhenValued, Source, valueless } from "../state/internal.js";
import { storedText } from "../store/text.js";
import { ReferenceCached } from "./cached-member.js";
import { withLinkedAbortSignal } from "./ctx.js";
import { subscribe } from "./events.js";
import { referenceQueries, } from "./named-query.js";
import { ReferenceOrdered } from "./ordered-member.js";
import { ParkedCalls } from "./parked.js";
import { LOADING, ReferenceState } from "./ref-state.js";
import { ReferenceEvents, ReferenceEventTaps } from "./reference-events.js";
import { ReferenceKeys } from "./reference-keys.js";
import { ReferenceSource } from "./reference-source.js";
/** A walk starting here: `ref.retry()`'s, with the first host's budget, or a `retry` message's, with one hop less. */
export function retryWalk(hops = RETRY_HOPS) {
    return { visited: new Set(), hops };
}
const WAIT = { kind: "wait" };
const DONE = { kind: "done" };
/** What a reference tells its named queries' readers when its object has another live instance: shared, never written. */
const ANOTHER_INSTANCE = { kind: "instance" };
/** A remote reference's key to whether the last state it settled in was live (`useLive`, `TuiScope.live`). */
export const WAS_LIVE = Symbol("chord.wasLive");
/**
 * A reference's binding to its object: counted by the object as one of its references while bound, and told of each
 * change of its state. Calls run while live, park while loading (sent in order once live) and reject while failed.
 * Released, or ended with its object, it ends the watches taken through it and rejects the calls made through it.
 */
export class Binding {
    reference;
    /** Who calls through this reference: the principal it was got as, and this host's incarnation. */
    caller;
    /** The contract's name, for errors. */
    #name;
    /** The consumer's contract (its version is the binding's) until the reference is released (it keeps none then). */
    #contract;
    /** How long a call made while loading waits: the reference's `readyTimeout`. */
    #parkTimeout;
    #state;
    /** The watches taken through it, ended with it; made by the first. */
    #watches;
    /**
     * Aborted when the reference ends: its calls' callers are rejected and their handlers' contexts aborted. Made by the
     * first call and dropped at the end, so a released reference keeps no error (whose stack keeps its frames).
     */
    #calls;
    /** Calls made while loading; made by the first. */
    #parked;
    /**
     * Waits for a state (getters, member watches before the first binding); each checks the state at every change.
     * Made by the first.
     */
    #waiters;
    /** `ref.state`, made on first access. */
    #refState;
    /** The keys its object's factory pinned with `ref.member.at(key)`: pinned once bound, released with it. */
    #ats = NO_ITEMS;
    /** Its state members as consumers follow them (`ReferenceSource`), by name; each made by its first use. */
    #sources;
    /** The keys of its object's keyed members it holds (key watches, `at(key)` pins); made by the first. */
    #heldKeys;
    /** The instance it attached to last: it takes last values only from that one (never one it never followed). */
    #attached;
    /** Whether presence lists show it: every reference but a restart's readiness bindings (`unlist`). */
    #listed = true;
    /** Its events, for a contract with event members only (one slot otherwise); dropped at its end (it keeps no host). */
    #events;
    /**
     * The state members it has not seen since it joined a shared remote object, each with its replica's count of values
     * then (decision "References share one wire hold"); one is seen once that count passes. Made at the join.
     */
    #unseen;
    /** The failure it waited with last: waiting again for the same cause shows the same state (`wait`). */
    #waited;
    /** Whether it was seen live or denied: from then on its grantable members are there only while granted (`#exposes`). */
    #decided = false;
    /** Whether the last state it settled in was live, not failed: a UI shows it while it loads again (`WAS_LIVE`). */
    #wasLive = false;
    /** Its grant at its version (`to`), by its target's it was read from: made when seen live, dropped by a denial. */
    #projection;
    /** Who reads its object's named queries: each told what they read changed (`followQueries`). */
    #queryFollowers;
    /** The instance its followers were told of last, held weakly: an ended instance is kept by nothing here. */
    #followedInstance;
    constructor(contract, batch, dependent, caller, parkTimeout, events) {
        this.#name = contract.name;
        this.#contract = contract;
        this.caller = caller;
        this.#parkTimeout = parkTimeout;
        this.#state = { kind: "unbound", batch, dependent };
        const reference = { release: () => this.release(), retry: () => this.retry() };
        Object.defineProperty(reference, "state", { get: () => this.#watchableState(), enumerable: true });
        const { members, grantable } = currentVersion(contract);
        // A grantable member is there while granted (slice 15 §1.4), the same object each time; the others always.
        const expose = (member, value) => {
            if (!grantable.has(member))
                reference[member] = value;
            else {
                const get = () => (this.#exposes(member) ? value : undefined);
                Object.defineProperty(reference, member, { get, enumerable: true });
            }
        };
        // Event bookkeeping only for a contract with event members: others pay nothing for events per binding.
        if (members.events.size > 0) {
            this.#events = { host: events, at: undefined, taps: undefined };
            for (const member of members.events.keys())
                expose(member, new ReferenceEvents(this, member));
        }
        for (const member of members.state.keys())
            expose(member, new ReferenceMember(this, member));
        for (const [member, { key }] of members.keyed)
            reference[member] = new ReferenceKeyed(this, member, key);
        for (const [member, queries] of members.queries)
            reference[member] = referenceQueries(this, member, queries);
        for (const [member, data] of members.ordered)
            reference[member] = new ReferenceOrdered(this, member, data);
        for (const [member, facts] of members.cached)
            reference[member] = new ReferenceCached(this, member, facts.keys());
        for (const [member, method] of members.methods) {
            // A method without arguments omits them; `null` is their internal and wire form.
            expose(member, takesNoArgs(method)
                ? async (context) => this.#call(member, null, context)
                : async (args, context) => this.#call(member, args, context));
        }
        if (contract.kind === "remote") {
            Object.defineProperty(reference, "granted", { get: () => this.#granted(), enumerable: true });
            Object.defineProperty(reference, WAS_LIVE, { get: () => this.#wasLive });
        }
        // Built from the contract's own member lists.
        this.reference = reference;
    }
    /** The consumer's contract: its version is the binding's. Only an unreleased binding is asked. */
    get contract() {
        return this.#contract;
    }
    /** The object whose attempt declared this reference, until it is released. */
    get dependent() {
        const state = this.#state;
        return state.kind === "released" ? undefined : state.dependent;
    }
    /** Whom it acts for (the unbound index's revocation). */
    get principal() {
        return this.caller.principal;
    }
    /** The reference's state. */
    get refState() {
        const state = this.#state;
        if (state.kind === "bound") {
            // A bound reference keeps its contract until it is released.
            const { version, fingerprint } = this.#contract;
            const shown = state.target.stateFor(version, fingerprint);
            // Live once its members have values (ERNDL-1242: a member its version has plain that its object's version
            // has followed has its first outcome): its getters, dependents and `ref.state` wait until then.
            return shown.kind === "live" && !state.target.hydratedFor(version) ? LOADING : shown;
        }
        if (state.kind === "waiting")
            return state.failure ?? LOADING;
        if (state.kind === "refused")
            return state.failure;
        return state.kind === "unbound" ? LOADING : state.state;
    }
    /** The object it is bound to; `undefined` while it is not bound. */
    get target() {
        return this.#state.kind === "bound" ? this.#state.target : undefined;
    }
    /** The object in errors: its label once bound, else the contract's name. */
    get label() {
        return this.#state.kind === "bound" ? this.#state.target.label : this.#name;
    }
    /** The error of the object's last failure while none went live since, or of the check that left it unbound. */
    get lastFailure() {
        const state = this.#state;
        if (state.kind === "refused")
            return state.failure.cause.error;
        if (state.kind === "waiting")
            return state.failure?.cause.error;
        return state.kind === "bound" ? state.target.lastFailure : undefined;
    }
    /**
     * Binds to `target`, which counts this binding as a reference; its members and keys follow what `target` shows now
     * (one frame from their last values), and the reference takes its state.
     */
    bind(target) {
        const state = this.#state;
        if (state.kind === "unbound")
            this.#boundTo(target, state.batch, state.dependent);
    }
    /** Counted by `target` as a reference: its members and keys follow what `target` shows now, and it is told. */
    #boundTo(target, batch, dependent) {
        this.#state = { kind: "bound", batch, dependent, target };
        target.hold(this);
        // `hold` may release it at once (a presence derive): `retarget` sees that. A batch only when members move.
        if (this.following)
            batch.within(() => this.retarget(), BACKGROUND_CONTEXT);
        else
            this.retarget();
        this.moved();
    }
    /** Whether its members or keys were used: `retarget` moves them (in a batch). */
    get following() {
        return this.#sources !== undefined || this.#heldKeys !== undefined;
    }
    /**
     * It joined a shared remote object that was bound already: `unseen` are the members it has not seen, with their
     * replicas' counts of values now. Until a value arrives for one, it shows no last value of it from before the join
     * (as on a fresh failed snapshot), whether it is read meanwhile or not. A member it holds a value of its own for (a
     * binding that followed another object before) keeps its history.
     */
    joined(unseen) {
        for (const [member, count] of unseen) {
            const source = this.#sources?.get(member);
            if (source !== undefined && !source.unbound)
                continue;
            this.#unseen ??= new Map();
            this.#unseen.set(member, count);
            source?.unseen(() => this.#seen(member));
        }
    }
    /**
     * Moves to `target` keeping everything of its own (its reference, watches, subscriptions, waiters, calls, last
     * values, unseen members): a reference retrying alone after `too_large/part` (decision "References share one wire
     * hold"). Its previous target let it go already; its members and keys follow `target`, and it is told.
     */
    transfer(target) {
        const state = this.#state;
        if (state.kind === "bound")
            this.#boundTo(target, state.batch, state.dependent);
    }
    /**
     * Inside a batch when `following`: its members and keys follow what its object shows now (`Target.followed`): the live instance's
     * members (moved there, one frame each), or their last values (one `failed` call for a failure). The first time it
     * points at nothing, every member of its version gets its last value, read or not.
     */
    retarget() {
        const state = this.#state;
        if (state.kind !== "bound")
            return;
        const { target } = state;
        const { version } = this.contract;
        const attachable = target.attachable;
        if (this.#events !== undefined)
            this.#retargetEvents(this.#events, attachable);
        if (attachable !== undefined)
            this.#attached = attachable;
        // Detaching from an instance it attached to: every member keeps its last value (none before it ever attached).
        else if (this.#attached !== undefined)
            this.#keepAll();
        const attached = this.#attached;
        for (const [member, source] of this.#sources ?? [])
            place(source, target.followed(member, version), attached);
        // Its last values taken: it keeps no node of that instance (GC).
        if (attachable === undefined)
            this.#attached = undefined;
        this.#heldKeys?.follow(BACKGROUND_CONTEXT);
        this.#toldOfInstance(target.instance);
    }
    /**
     * Tells the readers of its object's named queries of another live instance (not of none: a provider's own reads
     * retire with its attempt, a facade's readers are told at its seal).
     */
    #toldOfInstance(instance) {
        const followers = this.#queryFollowers;
        if (followers === undefined || followers.size === 0)
            return;
        // A live instance is an object (an attempt, a remote object's binding).
        if (typeof instance !== "object" || instance === null || instance === this.#followedInstance?.deref())
            return;
        this.#followedInstance = new WeakRef(instance);
        this.queriesChanged(ANOTHER_INSTANCE);
    }
    /**
     * Tells the readers of its object's named queries what they read changed: its object has another live instance,
     * or (a facade) some of its `queries` members moved or stopped serving (`ChordObject.queriesChanged`).
     */
    queriesChanged(change) {
        const followers = this.#queryFollowers;
        if (followers === undefined || followers.size === 0)
            return;
        for (const follower of followers.snapshot())
            follower.queriesChanged(change);
    }
    /**
     * Tells `follower` of what its object's named queries read from now on (a restart's successor: the readers read
     * that one's, slice 14 §3.2; a facade's members moving or stopping), until `unfollowQueries`.
     */
    followQueries(follower) {
        // Most references have one reader of its named queries: no `Set` for it (184 B for as long as it reads).
        this.#queryFollowers ??= new SmallSet();
        this.#queryFollowers.add(follower);
        const instance = this.target?.instance;
        if (this.#followedInstance === undefined && typeof instance === "object" && instance !== null) {
            this.#followedInstance = new WeakRef(instance);
        }
    }
    /** Stops telling `follower`. */
    unfollowQueries(follower) {
        this.#queryFollowers?.delete(follower);
    }
    /**
     * Its event members follow `attachable` from the host's counter value now, when it is another instance than they
     * follow: only while it shows its object live (a failed instance's admitted commits still reach its members, never
     * its events; decision "Events: fire-and-forget members").
     */
    #retargetEvents(events, attachable) {
        const instance = this.refState.kind === "live" ? attachable : undefined;
        if (instance === events.at?.instance)
            return;
        events.at = instance === undefined ? undefined : { instance, boundAt: events.host.counter };
        events.taps?.retarget(events.at);
    }
    /**
     * Its object left it (slice 7b §6): its type was removed, or its provider no longer binds its version. The request
     * waits unbound with `removal.cause` in the host's index, its members and keys keeping their last values (taken from
     * the instance it leaves; one `failed` call), and binds again, by name, when a publication serves it: its members
     * move to the next object's instance and its keys pin there again (one frame each); parked calls flush or reject;
     * presence lists it again.
     */
    removed(removal) {
        const state = this.#state;
        if (state.kind !== "bound")
            return;
        const { error } = removal.cause;
        state.batch.within(() => {
            // Its last values from the instance it attached to (one refused at its binding attached to none).
            if (this.#attached !== undefined)
                this.#keepAll();
            for (const source of this.#sources?.values() ?? [])
                source.fail(error, BACKGROUND_CONTEXT);
            this.#heldKeys?.fail(error, BACKGROUND_CONTEXT);
        }, BACKGROUND_CONTEXT);
        // Its last values taken: it keeps no node of that instance (GC).
        this.#attached = undefined;
        // Unbound: no events until it binds again (then from that binding's counter value, even to the same instance).
        const events = this.#events;
        if (events !== undefined) {
            events.at = undefined;
            events.taps?.retarget(undefined);
        }
        this.#state = { kind: "unbound", batch: state.batch, dependent: state.dependent };
        removal.host.rewait(this, this.contract, removal);
    }
    /**
     * Every state member of its version the instance it attached to was granted (its object may be live no more) gets a
     * source, read or not, so each keeps a last value while it points at nothing (no-op for one already made). The
     * grant is its own, at its version (an older consumer's names: a member removed since included), as the instance's
     * last live binding gave it.
     */
    #keepAll() {
        const version = currentVersion(this.contract);
        const { state } = grantedMembers(version, this.#projection?.to ?? NO_GRANTS);
        // A followed member keeps a value only while followed (ERNDL-1242): only one with a source can be.
        for (const member of state.keys())
            if (!version.followed.has(member))
                this.#memberSource(member);
    }
    /**
     * Leaves the reference unbound in the host's unbound index (`leave` takes it out): `loading` before the publication
     * (no `cause`), else `failed` with `cause` (`waiting`); `place` checks it again when the index wakes it.
     */
    wait(cause, place, leave) {
        const state = this.#state;
        if (state.kind !== "unbound")
            return;
        // Kept while it waits: its stack made text now, so it keeps none of the frames' objects (an ended instance's).
        if (cause !== undefined)
            void cause.error.stack;
        // Waiting again for the same cause (placed again and refused again) is no change: the same state, no frame.
        const last = this.#waited;
        const same = cause !== undefined && last !== undefined && sameCause(last.cause, cause);
        const failure = cause === undefined || same ? last : { kind: "failed", cause, retryAt: undefined };
        this.#waited = failure;
        const { batch, dependent } = state;
        this.#state = { kind: "waiting", batch, dependent, failure, place, leave };
        // Unchanged while loading: nothing to tell.
        if (failure !== undefined)
            this.moved();
    }
    /** Woken by the unbound index (out of it already): checked again where it goes. */
    wake() {
        const state = this.#state;
        if (state.kind !== "waiting")
            return;
        const { batch, dependent } = state;
        this.#state = { kind: "unbound", batch, dependent };
        state.place();
    }
    /**
     * A reference that cannot be bound (where it goes refused it): failed broken with `cause` until `ref.retry()` runs
     * `bind` again (a route's `authorize` may admit it later).
     */
    refuse(cause, bind) {
        const state = this.#state;
        if (state.kind !== "unbound")
            return;
        const failure = { kind: "failed", cause, retryAt: undefined };
        this.#state = { kind: "refused", batch: state.batch, dependent: state.dependent, failure, bind };
        this.moved();
    }
    /**
     * The state may have changed: `ref.state`'s watches are told; live sends the parked calls in order, failed
     * rejects them with the cause; waits for a state decide; the object whose attempt declared it re-evaluates.
     */
    moved() {
        this.#refState?.moved();
        const bound = this.#state;
        // Its events follow what it shows: an older version's reference goes live once its implied members have their
        // first outcome (ERNDL-1242), which no retarget tells; its taps start there, from the counter then.
        if (this.#events !== undefined && bound.kind === "bound")
            this.#retargetEvents(this.#events, bound.target.attachable);
        const state = this.refState;
        this.#settled(state);
        if (state.kind === "live") {
            this.#parked?.flush((method, args, context) => this.#send(method, args, context), () => this.refState.kind === "live");
        }
        else if (state.kind === "failed") {
            this.#parked?.reject(state.cause.error);
        }
        if (this.#waiters !== undefined)
            for (const waiter of [...this.#waiters])
                waiter.check();
        this.dependent?.dependencyMoved();
    }
    /** Whether presence lists show it (§19). */
    get listed() {
        return this.#listed;
    }
    /** Keeps it out of presence lists, before it binds: a restart's readiness binding is no consumer of its own. */
    unlist() {
        this.#listed = false;
    }
    /** Whether its members have values now: bound to an object that shows it live and has them. */
    #hydratedNow() {
        const state = this.#state;
        return state.kind === "bound" && state.target.hydratedFor(this.contract.version) && this.refState.kind === "live";
    }
    /** Resolves once `done(state)` holds, checked now and at every change; rejects at its end or `context`'s abort. */
    until(done, context) {
        return this.#until((state) => (done(state) ? DONE : WAIT), context);
    }
    /**
     * Calls `moved` at every change of the reference's state from now on, until the returned release or the
     * reference's end: `until` for a wait that is never done, without its promise and its abort listener (a decision
     * follows each of its references so, slice 14 §2.2, and ends all its follows by one listener). Not called now: its
     * caller does that once it kept the release, which that first telling may need. `undefined` for a released
     * reference, which tells nothing.
     */
    followState(moved) {
        if (this.#state.kind === "released")
            return undefined;
        const end = () => this.#forget(waiter);
        const waiter = { check: moved, end };
        this.#waiters ??= new Set();
        this.#waiters.add(waiter);
        return end;
    }
    /**
     * Resolves when the reference is live (its members have values: `refState`); rejects with a broken or denied
     * failure's error (neither heals by waiting), or its end. Getters wait for it.
     */
    live(context) {
        return this.#until((state) => {
            if (state.kind === "live")
                return DONE;
            if (state.kind !== "failed")
                return WAIT;
            const { kind, error } = state.cause;
            return kind === "broken" || kind === "denied" ? { kind: "failed", error } : WAIT;
        }, context);
    }
    /**
     * The state member behind `member`, as consumers follow it (`ReferenceSource`): the instance's member while its
     * object is live, its last value while it points at nothing; reads throw `released`, the failure's error, or
     * `not_ready` when it never had a value.
     */
    member(member) {
        return this.#memberSource(member);
    }
    /** The source of state member `member`, made by its first use, following what its target shows now. */
    #memberSource(member) {
        this.#sources ??= new Map();
        let source = this.#sources.get(member);
        if (source !== undefined)
            return source;
        const state = this.#state;
        // A released reference throws its end (`#target`): it makes no source.
        if (state.kind === "released")
            throw state.state.error;
        const followed = currentVersion(this.contract).followed.has(member) ? { member, reference: this } : undefined;
        source = new ReferenceSource(state.batch, this, followed);
        this.#sources.set(member, source);
        if (this.#unseen?.has(member) === true)
            source.unseen(() => this.#seen(member));
        // New, nothing follows it yet: placing it needs no batch.
        if (state.kind === "bound")
            place(source, state.target.followed(member, this.contract.version), this.#attached);
        return source;
    }
    /**
     * Whether member `member`, unseen at its join, took a value since (its replica's count of values passed the one
     * recorded then, also across rebinds and a private retry's copies): from then on it is seen for good.
     */
    #seen(member) {
        const count = this.#unseen?.get(member);
        if (count === undefined)
            return true;
        const generation = this.target?.generationOf(member);
        if (generation === undefined || generation <= count)
            return false;
        this.#unseen.delete(member);
        return true;
    }
    /** Followed member `member` is followed through it now, or no longer: its object is told (a remote one asks for it). */
    memberFollowed(member, followed) {
        const state = this.#state;
        if (state.kind === "bound")
            state.target.memberFollowed(member, followed);
    }
    /** The followed members followed through it now, each once (its object counts them while it holds it). */
    followedMembers() {
        const sources = this.#sources;
        const { followed } = currentVersion(this.contract);
        if (sources === undefined || followed.size === 0)
            return NO_ITEMS;
        let members = NO_ITEMS;
        for (const member of followed) {
            if ((sources.get(member)?.followers ?? 0) > 0)
                members = appended(members, member);
        }
        return members;
    }
    /** What a read of a member that never had a value throws: `released`, the failure's error, or `not_ready`. */
    none() {
        try {
            this.#target();
        }
        catch (error) {
            return error;
        }
        return new ChordError({ code: "not_ready", message: `${this.label}: not live yet` });
    }
    /**
     * Subscribes `listener` to event member `member` at once, bound or not: it gets what this reference receives while
     * it is bound to an instance that has the member (granted it). Rejects `released` once released, and an aborted
     * `context`'s reason.
     */
    subscribeEvents(member, listener, context) {
        const state = this.#state;
        if (state.kind === "released")
            return Promise.reject(state.state.error);
        const taps = this.#taps();
        return subscribe(
        // Its contract has event members (`member` is one) and it is not released: it has its events.
        this.#events.host, listener, context, (subscription) => taps.subscribe(member, subscription), (subscription) => this.#events?.taps?.unsubscribe(member, subscription));
    }
    /**
     * Feeds `node` (an object's member re-exposing event member `member`) what this reference receives, until
     * `unforwardEvents`; nothing for a released reference.
     */
    forwardEvents(member, node) {
        if (this.#state.kind !== "released")
            this.#taps().forward(member, node);
    }
    /** Stops feeding `node`. */
    unforwardEvents(member, node) {
        this.#events?.taps?.unforward(member, node);
    }
    /** Its event taps, made by the first use at its version, tapped on the instance it points at. */
    #taps() {
        // Asked only for an event member of its contract, while it is not released: it has its events.
        const events = this.#events;
        events.taps ??= new ReferenceEventTaps(this.contract.version, events.at);
        return events.taps;
    }
    /** The keyed member `member`'s slot (slice 6a §12), as `member` resolves a state member. */
    keyedSlot(member) {
        return this.#target().keyedMember(member);
    }
    /**
     * Where the named query `name` of `queries` member `member` stands (`ResolvedQuery`): its object's, while bound and
     * not failed; else this reference's own state says it: loading before its binding, failed with its cause.
     */
    resolveQuery(member, name) {
        const bound = this.#bound();
        return bound.kind === "bound" ? bound.target.resolveQuery(member, name, this.contract) : bound;
    }
    /** Where ordered member `member` stands (`ResolvedOrdered`), as `resolveQuery` resolves a named query. */
    resolveOrdered(member) {
        const bound = this.#bound();
        return bound.kind === "bound" ? bound.target.resolveOrdered(member, this.contract) : bound;
    }
    /** Where `cached` member `member` stands (`ResolvedCached`), as `resolveQuery` resolves a named query. */
    resolveCached(member) {
        const bound = this.#bound();
        return bound.kind === "bound" ? bound.target.resolveCached(member, this.contract) : bound;
    }
    /** How this reference reads keyed member `member`'s documents (`Target.keyedMapping`), as `keyedSlot` resolves. */
    keyedMapping(member) {
        return this.#target().keyedMapping(member, this.contract.version);
    }
    /**
     * Holds `key` of keyed member `member` (a key watch, a factory's `at(key)`, an object re-exposing this member): its
     * source, pinned on the live instance and following its object's instances (`ReferenceKeys`); `release` once.
     */
    pinKey(member, key, context) {
        const state = this.#state;
        if (state.kind === "released")
            return Promise.reject(state.state.error);
        this.#heldKeys ??= new ReferenceKeys({
            batch: state.batch,
            version: this.contract.version,
            target: () => this.target,
            none: () => this.none(),
        });
        return this.#heldKeys.hold(member, key, context);
    }
    /** The bound object unless it failed: throws `released`, the failure's error, `not_ready` before the binding. */
    #target() {
        const bound = this.#bound();
        if (bound.kind === "bound")
            return bound.target;
        throw bound.error;
    }
    /**
     * The bound object unless it failed, by its state: `loading` before the binding (unbound, or waiting with no
     * failure yet), `failed` with the error of its failure or release.
     */
    #bound() {
        const state = this.#state;
        switch (state.kind) {
            case "bound": {
                const current = this.refState;
                // Its own state, no copy (the binding's state carries its target).
                return current.kind === "failed" ? { kind: "failed", error: current.cause.error } : state;
            }
            case "unbound":
                return { kind: "loading", error: this.#notLiveYet() };
            case "waiting":
                if (state.failure === undefined)
                    return { kind: "loading", error: this.#notLiveYet() };
                return { kind: "failed", error: state.failure.cause.error };
            case "refused":
                return { kind: "failed", error: state.failure.cause.error };
            case "released":
                return { kind: "failed", error: state.state.error };
        }
    }
    #notLiveYet() {
        return new ChordError({ code: "not_ready", message: `${this.#name}: not live yet` });
    }
    /**
     * A watch of `member` that ends when this reference is released, through its member (`ReferenceSource`): opened at
     * once once it has a value (its last one while its object is not live, frames again when it is); before its first
     * value it waits for its object's (`firstValues`: through failures, until the reference ends or `context` aborts).
     */
    async watch(member, context) {
        // Checked here too: a constant's own watch has no batch to check. A released reference throws below.
        if (this.#state.kind !== "released")
            this.#state.batch.assertOutside("watch");
        const source = this.#memberSource(member);
        // Never had a value: it waits for its object's, as before the first binding.
        if (source.unbound)
            await this.firstValues(context);
        // A followed member has a value once followed (ERNDL-1242): it waits for it.
        if (valueless(source))
            return this.follow(await openWhenValued(source, () => source.openWatch(context), context));
        return this.follow(source.openWatch(context));
    }
    /**
     * Resolves once its object's members have values (its first binding, for a watch on a reference that never had any);
     * rejects only when the reference ends (released, revoked, its host closed) or `context` aborts: a failure is waited
     * through (Opus G3).
     */
    async firstValues(context) {
        if (this.#hydratedNow())
            return;
        await this.#until((state) => (state.kind === "live" ? DONE : WAIT), context);
    }
    /** Resolves once the object's members have values; rejects when the reference fails or is released first. */
    async hydrated(context) {
        if (this.#hydratedNow())
            return;
        await this.#until((state) => {
            if (state.kind === "live")
                return DONE;
            if (state.kind === "failed")
                return { kind: "failed", error: state.cause.error };
            return WAIT;
        }, context);
    }
    /**
     * Ends `watch` when this reference is released; returns it. A watch opened while the reference was released (an
     * async keyed watch racing `release`) is ended at once, its pin with it, and the caller gets `released`.
     */
    follow(watch) {
        if (this.#state.kind === "released") {
            watch.end({ kind: "ended" });
            throw this.#state.state.error;
        }
        this.#watches ??= new Set();
        const watches = this.#watches;
        watches.add(watch);
        void watch.closed.then(() => watches.delete(watch));
        return watch;
    }
    /**
     * `ref.member.at(key)`: only while its object's factory runs (the reference not yet bound); pinned once bound
     * (`pinKeys`), released with the reference.
     */
    at(member, key) {
        if (this.#state.kind !== "unbound" || this.#state.dependent === undefined) {
            throw new Error(`${this.#name}: ${member}.at(key) is valid only in the factory`);
        }
        const at = new KeyedMemberAt(this, member, key);
        this.#ats = appended(this.#ats, at);
        return at;
    }
    /** Whether its object's factory pinned keys on it (`at(key)`). */
    get pinsKeys() {
        return this.#ats.length > 0;
    }
    /**
     * Pins the keys of `at(key)` on the live object's keyed members and loads those not in memory, before the
     * dependent goes live (slice 6a §12); `undefined` when there are none. A failed load rejects.
     */
    pinKeys(context) {
        if (this.#ats.length === 0)
            return undefined;
        return (async () => {
            for (const at of this.#ats)
                await at.pin(this, context);
        })();
    }
    /**
     * `ref.retry()`, as a step of `walk` (a new one for `ref.retry()`, passed on through parked objects): the object is
     * asked for an attempt now (ignored unless failed; a parked one passes it on); a refused reference is placed again;
     * one waiting in the index is left as it is (an event wakes it).
     */
    retry(walk = retryWalk()) {
        const state = this.#state;
        if (state.kind === "bound") {
            state.target.retry(walk, this);
            return;
        }
        if (state.kind !== "refused")
            return;
        this.#state = { kind: "unbound", batch: state.batch, dependent: state.dependent };
        this.moved();
        state.bind();
    }
    /** Releases the reference (idempotent); the object may end when it was its last. */
    release() {
        const state = this.#state;
        if (state.kind === "released")
            return;
        state.batch.assertOutside("release");
        // First: an object over a link rejects the calls itself and sends no cancel for them.
        if (state.kind === "bound")
            state.target.unhold(this);
        this.end(this.#released());
    }
    /**
     * Ends the reference without releasing it from its object (it ended): watches end, calls (running and parked)
     * reject with `error`, `ref.state` is `ended` with it; the object whose attempt declared it checks again.
     */
    end(error) {
        // Kept by `ref.state`: its stack is made text now, so the error holds none of the frames' objects.
        void error.stack;
        const ended = { kind: "ended", error };
        const previous = this.#state;
        this.#state = { kind: "released", state: ended };
        this.#contract = undefined;
        if (previous.kind === "waiting")
            previous.leave();
        for (const at of this.#ats)
            at.release();
        // Its subscriptions end and its event members untap (taken out first: a stopping subscription finds none).
        const eventTaps = this.#events?.taps;
        this.#events = undefined;
        eventTaps?.end();
        // Its members' and keys' watches end, derives over them are marked; their instance subscriptions go.
        const sources = this.#sources;
        const keys = this.#heldKeys;
        this.#sources = undefined;
        this.#heldKeys = undefined;
        this.#attached = undefined;
        this.#unseen = undefined;
        if (previous.kind !== "released" && (sources !== undefined || keys !== undefined)) {
            const end = () => {
                for (const source of sources?.values() ?? [])
                    source.end(error);
                keys?.end(error);
            };
            // A batch only when something still follows them (an ending object's derives detached already).
            const used = keys !== undefined || [...(sources?.values() ?? [])].some((source) => source.inUse);
            if (used)
                previous.batch.within(end, BACKGROUND_CONTEXT);
            else
                end();
        }
        this.#calls?.abort(error);
        this.#calls = undefined;
        this.#parked?.reject(error);
        this.#parked = undefined;
        if (this.#watches !== undefined)
            for (const watch of this.#watches)
                watch.end({ kind: "ended" });
        this.#refState?.released(ended);
        // Each removes itself; promise reactions run later.
        if (this.#waiters !== undefined)
            for (const waiter of this.#waiters)
                waiter.end(error);
        // An ended dependency breaks a parked dependent (it cannot come back).
        if (previous.kind !== "released")
            previous.dependent?.dependencyMoved();
    }
    #call(method, args, context) {
        const state = this.refState;
        switch (state.kind) {
            case "live":
                // Calls queued before it went live are still being sent: a new one never overtakes them.
                if (this.#parked?.waiting)
                    return this.#parked.park(method, args, context);
                return this.#send(method, args, context);
            case "loading":
                this.#parked ??= new ParkedCalls(this.#parkTimeout, this.label);
                return this.#parked.park(method, args, context);
            case "failed":
                throw state.cause.error;
            case "ended":
                throw state.error;
        }
    }
    /** Calls the live object; the call is aborted when the reference ends. */
    #send(method, args, context) {
        // Only a bound reference is live.
        const { target } = this.#state;
        this.#calls ??= new AbortController();
        const linked = withLinkedAbortSignal(this.#calls.signal, context);
        return target.call(method, args, this, linked.context).finally(linked.release);
    }
    /**
     * Settles once `decide` does for the reference's state, checked now and at every change; rejects when the reference
     * ends (with its error, `released` when it is released already) or `context` aborts.
     */
    #until(decide, context) {
        if (this.#state.kind === "released")
            return Promise.reject(this.#state.state.error);
        const { promise, resolve, reject } = Promise.withResolvers();
        const signal = context.abortSignal;
        const settle = (done) => {
            this.#forget(waiter);
            signal?.removeEventListener("abort", abort);
            done();
        };
        const waiter = {
            check: () => {
                const decision = decide(this.refState);
                if (decision.kind === "done")
                    settle(resolve);
                else if (decision.kind === "failed")
                    settle(() => reject(decision.error));
            },
            end: (error) => settle(() => reject(error)),
        };
        const abort = () => settle(() => reject(signal?.reason));
        this.#waiters ??= new Set();
        this.#waiters.add(waiter);
        signal?.addEventListener("abort", abort, { once: true });
        if (signal?.aborted)
            abort();
        else
            waiter.check();
        return promise;
    }
    /** `waiter` waits no more; the set goes with its last one (a getter's wait is over once its reference is live). */
    #forget(waiter) {
        const waiters = this.#waiters;
        if (waiters === undefined)
            return;
        waiters.delete(waiter);
        if (waiters.size === 0)
            this.#waiters = undefined;
    }
    #watchableState() {
        if (this.#refState !== undefined)
            return this.#refState;
        const state = this.#state;
        // A released reference's state never changes: it is made ended, keeping no batch.
        if (state.kind === "released") {
            const made = new ReferenceState(() => this.refState, undefined);
            made.released(state.state);
            this.#refState = made;
            return made;
        }
        this.#refState = new ReferenceState(() => this.refState, state.batch);
        return this.#refState;
    }
    /**
     * Whether grantable member `member` is there: granted, once it was live or denied; every one before, so a factory
     * wires a dependency that has not bound yet (slice 15 §1.4: `forbidden` once it binds without the grant).
     */
    #exposes(member) {
        const granted = this.#granted();
        return this.#decided ? granted.has(member) : true;
    }
    /** Its grant, read through: a rebind changes it in its batch, before `moved`; none before it; throws once released. */
    #granted() {
        const state = this.#state;
        if (state.kind === "released")
            throw state.state.error;
        if (state.kind === "bound")
            this.#settled(this.refState);
        return this.#projection?.to ?? NO_GRANTS;
    }
    /** Takes what `state` says: live, its target's grant at its version; denied, none; failed, it is live no more. */
    #settled(state) {
        if (state.kind === "failed") {
            this.#wasLive = false;
            if (state.cause.kind === "denied")
                [this.#decided, this.#projection] = [true, undefined];
        }
        if (state.kind !== "live")
            return;
        // At its own version (an older consumer has its version's names), read again only when its target's set changed.
        const target = this.#state.kind === "bound" ? this.#state.target : undefined;
        const granted = target?.granted ?? NO_GRANTS;
        if (this.#projection?.from !== granted) {
            const to = target === undefined ? NO_GRANTS : target.grantedFor(this.contract.version);
            this.#projection = { from: granted, to };
        }
        this.#wasLive = this.#decided = true;
    }
    /** The error of this reference's release by its holder (`released`, no reason). */
    #released() {
        return stackless({ code: "released", message: `${this.#name}: released` });
    }
}
/** A state member of a reference: the provider's member, followed through this reference. */
class ReferenceMember {
    #binding;
    #member;
    constructor(binding, member) {
        this.#binding = binding;
        this.#member = member;
    }
    get value() {
        return this.source.value;
    }
    watch(context) {
        return this.#binding.watch(this.#member, context);
    }
    /** The provider's member: a source or a constant. */
    get source() {
        return this.#binding.member(this.#member);
    }
}
/**
 * A keyed member of a reference (slice 6a §12): reads by key behave as calls (they wait while loading). A host-keyed
 * one takes addresses of its kind (checked: a trust boundary for JavaScript callers) and reads the provider's slot by
 * their canonical keys.
 */
class ReferenceKeyed {
    #binding;
    #member;
    /** The host kind the member's keys are addresses of; `undefined` for string keys. */
    kind;
    constructor(binding, member, kind) {
        this.#binding = binding;
        this.#member = member;
        this.kind = kind;
    }
    /** The provider slot's key of a key the consumer gave: an address's canonical key, or the string itself. */
    #key(key) {
        const kind = this.kind;
        // A string-keyed member's keys are strings (its type).
        if (kind === undefined)
            return key;
        const stored = keyOfAddress(kind, key);
        if (stored === undefined)
            throw invalid("args", `${this.#member}: expected an address of ${kind.kind}`);
        return storedText(stored, `${this.#member}: key`);
    }
    /** The provider's slot: the ultimate provider's, through re-exposures (rule 22). */
    get slot() {
        return this.#binding.keyedSlot(this.#member);
    }
    /** This member as another object re-exposing it has it: its keys held through this reference. */
    get keyed() {
        return { kind: "reexposed", binding: this.#binding, member: this.#member, key: this.kind?.kind };
    }
    async get(raw, context) {
        const key = this.#key(raw);
        await this.#binding.hydrated(context);
        const slot = this.slot;
        const map = this.#binding.keyedMapping(this.#member);
        const value = await slot.get(key, ownAccess(slot), context);
        return map === undefined || value === undefined ? value : map(value);
    }
    /**
     * A watch of the document at `key` across the object's attempts (it holds the key through the object), `undefined`
     * when absent; it ends with this reference.
     */
    async watch(raw, context) {
        const key = this.#key(raw);
        await this.#binding.firstValues(context);
        const slot = this.slot;
        if ((await slot.get(key, ownAccess(slot), context)) === undefined)
            return undefined;
        // Mapped to its version when older (slice 7b §7), across its object's instances (`ReferenceKeys`).
        const held = await this.#binding.pinKey(this.#member, key, context);
        // Retired between the read and now: absent.
        if (slot.current(slot.key(key)) === undefined) {
            held.release();
            return undefined;
        }
        let watch;
        try {
            watch = held.source.openWatch(context);
        }
        catch (error) {
            held.release();
            throw error;
        }
        void watch.closed.then(held.release);
        return this.#binding.follow(watch);
    }
    at(key) {
        // The pinned key's values are the member's documents.
        return this.#binding.at(this.#member, this.#key(key));
    }
}
/** A consumer reads its provider's keyed documents as the provider's own code may: current version, own token. */
function ownAccess(slot) {
    return { token: slot.owner.own, version: slot.definition.current.version };
}
/**
 * `ref.member.at(key)`: the key's source across the object's attempts once the reference is bound and the key held
 * (`pin`), until the reference ends (`release`, exactly once): then it drops the source (a retained reference keeps no
 * provider).
 */
class KeyedMemberAt {
    #binding;
    member;
    key;
    #state = { kind: "unpinned" };
    constructor(binding, member, key) {
        this.#binding = binding;
        this.member = member;
        this.key = key;
    }
    /** The key's source; `not_ready` before it is held, `released` after. */
    get source() {
        const state = this.#state;
        if (state.kind === "pinned")
            return state.source;
        const what = `${this.member}.at(${this.key})`;
        if (state.kind === "released")
            throw new ChordError({ code: "released", message: `${what}: released` });
        throw new ChordError({ code: "not_ready", message: `${what}: not loaded yet` });
    }
    get value() {
        return this.source.value;
    }
    async watch(context) {
        return this.#binding.follow(this.source.openWatch(context));
    }
    /**
     * Holds the key through `binding` (once), loaded, mapped to an older binding's version (slice 7b §7); nothing once
     * released (a hold that lands then is released).
     */
    async pin(binding, context) {
        if (this.#state.kind !== "unpinned")
            return;
        const held = await binding.pinKey(this.member, this.key, context);
        if (this.#state.kind !== "unpinned") {
            held.release();
            return;
        }
        this.#state = { kind: "pinned", source: held.source, release: held.release };
    }
    /** Releases the pin and drops the source (once). */
    release() {
        const state = this.#state;
        this.#state = { kind: "released" };
        if (state.kind === "pinned")
            state.release();
    }
}
/**
 * What a keyed member's value is (slice 6a §12): a keyed document handle's slot, or a reference's keyed member
 * (re-exposed); `undefined` for anything else.
 */
export function resolveKeyed(value) {
    if (value instanceof Keyed)
        return { kind: "own", slot: value.slot };
    if (value instanceof ReferenceKeyed)
        return value.keyed;
    return undefined;
}
/**
 * The watchable Chord follows behind a state member or a derive source (Q14): a source or a constant itself, a
 * singleton handle's slot, a reference member's provider member, a keyed member's pinned key (a key source itself for
 * `handle.at(key)`); `undefined` for anything else, a native watchable included.
 */
export function resolveWatchable(value) {
    if (value instanceof Singleton)
        return value.slot;
    if (value instanceof ReferenceMember)
        return value.source;
    if (value instanceof KeyedMemberAt)
        return value.source;
    if (value instanceof Source || value instanceof Constant)
        return value;
    return undefined;
}
/**
 * Points `source` at what its reference follows now (`Followed`), inside a batch; a new one takes its last value from
 * the instance that stopped, only when its reference was attached to that one (`attached`).
 */
function place(source, followed, attached) {
    switch (followed.kind) {
        case "live":
            source.bind(followed.source);
            return;
        case "lacking":
            source.vanish(followed.error, BACKGROUND_CONTEXT);
            return;
        case "denied":
            source.deny(followed.error, BACKGROUND_CONTEXT);
            return;
        case "loading":
            if (source.unbound && followed.last !== undefined && followed.instance === attached)
                source.bind(followed.last);
            source.hold();
            return;
        case "failed":
            if (source.unbound && followed.last !== undefined && followed.instance === attached)
                source.bind(followed.last);
            source.fail(followed.error, BACKGROUND_CONTEXT);
            return;
    }
}
//# sourceMappingURL=reference.js.map