// The member check (Q14): an implementation has exactly its contract's members (a remote one's plain members and the
// grantable ones granted to its caller, slice 15 §1.3), methods being functions, state members JSON watchables and
// event members the attempt's own sources or references' event members (decision "Events: fire-and-forget members");
// what a remote factory's return exposes for what was granted; and the resolution of what Chord follows behind every
// derive's declared sources (JSON and native) and every contribution to a registry (slice 8).
//
// The rule for watches across attempts (decision "References are the only indirection"): consumers' watches and
// derives over another object's member follow it through their reference's member (`reference-source.ts`) and keys
// (`reference-keys.ts`), passed straight through to the instance's own document or derive. While the object points at
// nothing they keep their last values (one `failed` call for a failure); when a new instance goes live they move by
// name to its member (a key pinned there again), whether a document or a derive: one frame from the last value, and
// every derive downstream recovers (decision "self healing"). A re-exposed member is the re-exposing object's
// reference member: it holds with that object, its provider's source goes on. A re-exposed `queries` member (a facade)
// lists a subset of its reference's queries with the same schemas; its readers read the owner's declarations. Holds
// over a link follow the live instance's members and take a snapshot at each binding.
import { currentVersion, grantedMembers, takesNoArgs, } from "../contracts/internal.js";
import { forbidden } from "../data/index.js";
import { invalid, sameJson } from "../data/internal.js";
import { RegistryContribution, } from "../registries/internal.js";
import { NativeSource } from "../state/internal.js";
import { checkCached } from "./cached-member.js";
import { OwnEventSource } from "./events.js";
import { resolveQueries } from "./named-query.js";
import { ReferenceOrdered } from "./ordered-member.js";
import { OrderedSource } from "./ordered-source.js";
import { resolveKeyed, resolveWatchable } from "./reference.js";
import { ReexposedEvents, ReferenceEvents } from "./reference-events.js";
/**
 * A projection's prototype: nothing of `Object.prototype`'s, so a member not granted reads `undefined` (a member named
 * `toString` included). Shared and empty: a projection stays a fast object, as one made by `{}`. Frozen: every
 * projection of every type shares it, so a write to it would show on all of them.
 */
const NO_MEMBERS = Object.freeze(Object.create(null));
/**
 * What a remote factory's return exposes to a caller granted `granted` (slice 15 §1.3): its plain members as returned,
 * its granted grantable methods, and its granted grantable state and event members built (their builders called now,
 * while the factory's declarations are open); nothing of a member not granted. Plugin code: a grantable member that is
 * no function fails the attempt.
 */
export function grantedImplementation(contract, implementation, granted) {
    const { grantable, members } = currentVersion(contract);
    if (grantable.size === 0)
        return implementation;
    const exposed = Object.create(NO_MEMBERS);
    // Plugin code: the member check establishes the rest of the shape.
    const fields = implementation;
    // for-in over its own keys: `Object.entries` made a list and a pair per member (0.35 KiB per attempt).
    for (const member in fields) {
        if (!Object.hasOwn(fields, member))
            continue;
        const value = fields[member];
        if (!grantable.has(member)) {
            exposed[member] = value;
            continue;
        }
        if (typeof value !== "function") {
            throw new Error(`${member}: a grantable member is a function (a builder of its state or events)`);
        }
        if (granted.has(member))
            exposed[member] = members.methods.has(member) ? value : value();
    }
    return exposed;
}
/**
 * Checks what a factory returned (plugin code; a remote one's as `grantedImplementation` exposed it): exactly the
 * contract's members, a remote one's plain members and the granted ones. `sources` owns the attempt's own event
 * sources (none declared: `undefined`), `ordered` lists its own ordered sources, `caches` tells its own caches (none
 * declared: `undefined`). Errors name the member (the failure cause adds the object).
 */
export function checkImplementation(contract, implementation, sources, ordered, caches, granted) {
    // The member check establishes the shape.
    const members = grantedMembers(currentVersion(contract), granted);
    return checkMembers(members, implementation, sources, ordered, caches);
}
/**
 * The error of a use of `member` (`what`: a method, a state member) that the object `label` lacks: `forbidden` for a
 * member grantable at `version` (the caller's; the current one by default) it was not granted (slice 15 §1.3: the
 * member exists), else `invalid/member`.
 */
export function lacking(label, contract, member, what, version = currentVersion(contract)) {
    if (version.grantable.has(member))
        return forbidden(`${label} has not granted "${member}"`);
    return invalid("member", `${label} has no ${what} "${member}"`);
}
/** No `queries` members: shared, never written. */
const NO_QUERIES = new Map();
/** No ordered members: shared, never written. */
const NO_ORDERED = new Map();
/** No `cached` members: shared, never written. */
const NO_CACHED = new Map();
/** The refusal of an ordered member implemented by a reference's ordered member (a facade, D232 6a). */
export function reexposedOrdered(member) {
    return new Error(`${member}: an ordered member is what self.ordered returned, not a reference's ordered member`);
}
/** The refusal of an ordered member implemented by anything but this factory's own `self.ordered` source. */
export function notOwnOrdered(member) {
    return new Error(`${member}: an ordered member is what this factory's self.ordered returned`);
}
/**
 * Checks the ordered members (ERNDL-1317; declaration policy, D232 6a): each is what this attempt's `self.ordered`
 * returned; a reference's ordered member re-exposed (a facade) is refused, as anything else.
 */
function checkOrdered(ordered, own, sources) {
    const checked = new Map();
    for (const member of ordered.keys()) {
        const value = own(member);
        if (value instanceof ReferenceOrdered)
            throw reexposedOrdered(member);
        if (!(value instanceof OrderedSource) || !sources.includes(value))
            throw notOwnOrdered(member);
        checked.set(member, value);
    }
    return checked;
}
/**
 * Checks the `queries` members: each is what `self.queries` returned, with a builder for every query the contract
 * lists (which takes the contract's argument schema), or a reference's `queries` member re-exposed with the schemas of
 * the queries it lists (`checkReexposed`).
 */
function checkQueries(queries, own) {
    const checked = new Map();
    for (const [member, data] of queries) {
        const implementation = resolveQueries(own(member));
        if (implementation === undefined) {
            throw new Error(`${member}: a queries member is what self.queries returned or a reference's queries member`);
        }
        if (implementation.kind === "reexposed")
            checkReexposed(member, data, implementation);
        else
            checkOwn(member, data, implementation.queries);
        checked.set(member, implementation);
    }
    return checked;
}
/** Checks an object's own named queries: a builder for every listed query (it takes the contract's argument schema). */
function checkOwn(member, data, declared) {
    for (const [name, schema] of data.args) {
        const query = declared.get(name);
        if (query === undefined)
            throw new Error(`${member}: no builder for the listed query "${name}"`);
        query.listed(schema);
    }
    for (const [name, query] of declared) {
        if (!query.checked)
            throw new Error(`${member}: query "${name}" is not listed and brings no argument schema`);
    }
}
/**
 * Checks a re-exposed `queries` member (declaration policy: plugin code is bundled without type checks): its reference's
 * member has every query this contract lists, with the same argument schema, and the same item schema, so readers get
 * what this contract says (results are not validated). Its contract is the one the reference bound with.
 */
function checkReexposed(member, data, { binding, member: source }) {
    // A reference's `queries` member is made from its contract's member of that name.
    const offered = currentVersion(binding.contract).members.queries.get(source);
    const from = `${binding.label}'s "${source}"`;
    if (!sameJson(offered.item.normal, data.item.normal)) {
        throw new Error(`${member}: re-exposes ${from} with another item schema`);
    }
    for (const [name, schema] of data.args) {
        const args = offered.args.get(name);
        if (args === undefined)
            throw new Error(`${member}: ${from} has no query "${name}"`);
        if (!sameJson(args.normal, schema.normal)) {
            throw new Error(`${member}: query "${name}" has another argument schema than ${from}`);
        }
    }
}
/** No event members: shared, never written. */
const NO_EVENTS = new Map();
/** No methods, state members or keyed members: shared, never written (each written only when the contract has some). */
const NO_METHODS = new Map();
const NO_STATE = new Map();
const NO_KEYED = new Map();
/**
 * Checks an implementation against `members` (exactly those, methods being functions, state members JSON watchables,
 * keyed members keyed document handles and event members the attempt's own sources or references' event members); a
 * method without arguments is called with the context alone.
 */
function checkMembers({ state, methods, keyed, events, queries, ordered, cached }, implementation, sources, orderedSources, caches) {
    // for-in over its own keys: `Object.keys` made a list per attempt.
    for (const member in implementation) {
        if (!Object.hasOwn(implementation, member))
            continue;
        if (!state.has(member) &&
            !methods.has(member) &&
            !keyed.has(member) &&
            !events.has(member) &&
            !queries.has(member) &&
            !ordered.has(member) &&
            !cached.has(member)) {
            throw new Error(`${member}: not a member`);
        }
    }
    // Own properties only: an inherited `toString` is no implementation of a member named so.
    const own = (member) => Object.hasOwn(implementation, member) ? implementation[member] : undefined;
    // Methods and state members are the contract's names with the object's values (a map of each per object kept
    // 216 B for names every object of the version shares); keyed members, rare, a map per object that has some.
    const calls = methods.size === 0
        ? NO_METHODS
        : memberValues(methods, (member, data) => {
            const method = own(member);
            if (typeof method !== "function")
                throw new Error(`${member}: a method is a function`);
            // A method with arguments is called as it is (no wrapper per object and method): plugin code, called
            // with its arguments and a context, whatever it returns made a promise by its caller.
            return takesNoArgs(data)
                ? withoutArgs(method)
                : method;
        });
    const watched = state.size === 0
        ? NO_STATE
        : memberValues(state, (member) => {
            const source = resolveWatchable(own(member));
            if (source === undefined)
                throw new Error(`${member}: a state member is a JSON watchable`);
            return source;
        });
    const checked = {
        methods: calls,
        state: watched,
        keyed: keyed.size === 0 ? NO_KEYED : new Map(),
        events: NO_EVENTS,
        queries: NO_QUERIES,
        ordered: NO_ORDERED,
        cached: NO_CACHED,
    };
    for (const [member, { key }] of keyed) {
        const resolved = resolveKeyed(own(member));
        if (resolved === undefined)
            throw new Error(`${member}: a keyed member is a keyed document handle`);
        // Declaration policy: the handle's keys are the member's (strings, or addresses of its host kind).
        const keys = resolved.kind === "own" ? resolved.slot.definition.current.host?.kind : resolved.key;
        if (keys !== key?.kind) {
            const what = (kind) => (kind === undefined ? "string keys" : `addresses of ${kind}`);
            throw new Error(`${member}: declared with ${what(key?.kind)}, implemented with ${what(keys)}`);
        }
        checked.keyed.set(member, resolved);
    }
    if (events.size > 0)
        checked.events = checkEvents(events, own, sources);
    if (queries.size > 0)
        checked.queries = checkQueries(queries, own);
    if (ordered.size > 0)
        checked.ordered = checkOrdered(ordered, own, orderedSources);
    if (cached.size > 0)
        checked.cached = checkCached(cached, own, caches);
    return checked;
}
/**
 * A method without arguments as Chord calls it, with the context alone. Made here, outside `checkMembers`: a closure
 * made there would keep that scope, and with it the factory's whole returned object, for the attempt's life.
 */
function withoutArgs(method) {
    return (_args, context) => method(context);
}
/**
 * One kind of a checked implementation's members as a map: the names its contract's version declares, shared by every
 * object of the version (`memberValues`), and the values of this object, in the same order. Never written once made.
 */
class MemberValues {
    #indexes;
    #values;
    constructor(indexes, values) {
        this.#indexes = indexes;
        this.#values = values;
    }
    get size() {
        return this.#values.length;
    }
    get(member) {
        const index = this.#indexes.get(member);
        return index === undefined ? undefined : this.#values[index];
    }
    has(member) {
        return this.#indexes.has(member);
    }
    forEach(callback, thisArg) {
        for (const [member, index] of this.#indexes)
            callback.call(thisArg, this.#values[index], member, this);
    }
    *entries() {
        for (const [member, index] of this.#indexes)
            yield [member, this.#values[index]];
    }
    keys() {
        return this.#indexes.keys();
    }
    values() {
        return this.#values.values();
    }
    [Symbol.iterator]() {
        return this.entries();
    }
}
/**
 * The values `valueFor` gives the members of `members` in the order this check iterates them, over their positions:
 * the version's (one map per kind, `memberIndexes`) while they are that order, else made from this iteration's and
 * kept in their place (a contract's members change while a kept `evolve` editor changes them: positions are never
 * those of another order). The values in a list of their exact length (a list's first push reserves 16 more).
 */
function memberValues(members, valueFor) {
    const cached = memberIndexes.get(members);
    const values = new Array(members.size);
    let count = 0;
    // The names as iterated, once they left the cached positions (or there are none).
    let names;
    for (const [member, data] of members) {
        values[count] = valueFor(member, data);
        if (names !== undefined)
            names.push(member);
        else if (cached?.get(member) !== count)
            names = [...namesBefore(cached, count), member];
        count++;
    }
    values.length = count;
    if (names === undefined && cached !== undefined && cached.size === count)
        return new MemberValues(cached, values);
    names ??= namesBefore(cached, count);
    const indexes = new Map(names.map((member, index) => [member, index]));
    memberIndexes.set(members, indexes);
    return new MemberValues(indexes, values);
}
/** The names at the first `count` positions of `indexes`, in their order. */
function namesBefore(indexes, count) {
    const names = new Array(count);
    if (indexes !== undefined)
        for (const [member, index] of indexes)
            if (index < count)
                names[index] = member;
    return names;
}
/** The positions of a version's members of one kind (its `MembersData` map, granted or not), gone with the version. */
const memberIndexes = new WeakMap();
/**
 * Checks event members: each is the attempt's own source (owned by `sources`) or a reference's event member, re-exposed
 * (the declaration boundary, Q14: only Chord-made event members).
 */
function checkEvents(events, own, sources) {
    const nodes = new Map();
    for (const member of events.keys()) {
        const value = own(member);
        if (value instanceof OwnEventSource && sources !== undefined && value.ownedBy(sources)) {
            nodes.set(member, value);
        }
        else if (value instanceof ReferenceEvents) {
            nodes.set(member, new ReexposedEvents(value));
        }
        else {
            throw new Error(`${member}: an event member is this object's own self.events() or a reference's event member`);
        }
    }
    return nodes;
}
/**
 * Resolves every derive's sources; errors name a derive by the member exposing it, else by its position. `report`
 * makes each derive's failure report, with the member exposing it when there is one (`derive_failed`).
 */
export function attachDerives(derives, state, report) {
    // Made only when a derive may be exposed: an admission's derives (no state members) and an attempt without derives
    // made a map and two lists for nothing (about 0.5 KiB per activation).
    if (derives.length === 0)
        return;
    const exposed = state.size === 0
        ? undefined
        : new Map([...state].map(([member, source]) => [source, member]));
    derives.forEach((derive, position) => {
        const member = exposed?.get(derive);
        const name = member ?? `derive #${position + 1}`;
        const resolve = (source, index) => {
            const resolved = resolveWatchable(source) ?? (source instanceof NativeSource ? source : undefined);
            if (resolved === undefined)
                throw new Error(`${name}: source ${index} is not a Chord watchable`);
            return resolved;
        };
        derive.attach(resolve, report(member));
    });
}
/**
 * A contribution of `contributor` at `version` to `record`, as Chord follows it: a Chord watchable (a source, a
 * constant, a document handle, a reference member, a native source: another registry's value too) is followed,
 * anything else is a plain value, whatever methods it has (registries carry natives).
 */
export function contributionOf(record, contributor, version, value) {
    return new RegistryContribution(record, contributor, version, contentOf(value));
}
/** What Chord follows behind a contribution: its JSON or native source when it is a Chord watchable. */
function contentOf(value) {
    if (value instanceof NativeSource)
        return { kind: "native", source: value };
    const source = resolveWatchable(value);
    return source === undefined ? { kind: "plain", value } : { kind: "json", source };
}
//# sourceMappingURL=members.js.map