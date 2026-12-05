// Contract handles: the branded, immutable value an app declares, its type-level shape, and the Chord-owned data
// behind it.
import { imagesAt } from "./images.js";
/** The data behind a contract handle; refuses spread and hand-built copies. */
export function contractData(contract) {
    const data = contracts.get(contract);
    if (data === undefined) {
        throw new Error(`${contract.name}: not a declared contract (spread and hand-built copies are refused)`);
    }
    return data;
}
const contracts = new WeakMap();
/** Whether a method takes no arguments: its argument schema is `null`, so its functions omit the argument. */
export function takesNoArgs(method) {
    // A schema's normal form is an object of keywords.
    const normal = method.args.normal;
    return normal.type === "null" && Object.keys(normal).length === 1;
}
/** A contract's current version. */
export function currentVersion(contract) {
    return contractData(contract).versions.at(-1);
}
/** The members of a contract's current version. */
export function currentMembers(contract) {
    return currentVersion(contract).members;
}
/**
 * The names of the state members, methods and event members of a contract's current version, grantable ones included,
 * in the order declared: for code that fills an implementation from another object's members. A local contract's keyed,
 * `queries`, ordered and `cached` members are not among them.
 */
export function memberNames(contract) {
    const { state, methods, events } = currentMembers(contract);
    return { state: [...state.keys()], methods: [...methods.keys()], events: [...events.keys()] };
}
/** Version `version` of a contract's history (an older consumer's binding, Q10). */
export function versionAt(contract, version) {
    const { versions } = contractData(contract);
    // Callers name a version the provider binds (`binds`): its history has it.
    return versions[versionIndex(versions, version)];
}
/**
 * Where `version` is in `versions`: a history's versions are contiguous from its base, so the index is the distance
 * from the base (outside the history: an index `versions` has no entry at).
 */
export function versionIndex(versions, version) {
    return version - versions[0].version;
}
/** Granted nothing: the shared empty set (a contract without ticks, a denied or unbound reference). */
export const NO_GRANTS = new Set();
/**
 * The members of `version` a binding granted `granted` has: its plain members and the granted ones. Shared per version
 * and set of granted members while anything has them: found by the set itself first (granted sets are shared,
 * `grantedSet` in `host/admission.ts`, so a bind makes no key), else by the granted members' names, whose entry holds
 * its members weakly and goes with them (no ever-growing table of the combinations a version saw).
 */
export function grantedMembers(version, granted) {
    if (version.grantable.size === 0)
        return version.members;
    const shapes = shapesOf(version);
    let members = shapes.bySet.get(granted);
    if (members !== undefined)
        return members;
    // Another set of the same names (a consumer's, a test's) shares the members of its names' key.
    const kept = [...version.grantable].filter((member) => granted.has(member)).sort();
    const key = JSON.stringify(kept);
    members = shapes.byNames.get(key)?.deref();
    if (members === undefined) {
        const plain = (entries) => new Map([...entries].filter(([member]) => !version.grantable.has(member) || granted.has(member)));
        const { state, methods, keyed, events, queries, ordered, cached } = version.members;
        members = {
            state: plain(state),
            methods: plain(methods),
            keyed,
            events: plain(events),
            queries,
            ordered,
            cached,
        };
        const ref = new WeakRef(members);
        shapes.byNames.set(key, ref);
        shapes.collected.register(members, { key, ref });
    }
    shapes.bySet.set(granted, members);
    return members;
}
/**
 * `version`'s granted members, made by the first. A function of its own: the registry's callback closes over this
 * function's variables alone (one made in `grantedMembers` kept the first set granted, and its members, alive).
 */
function shapesOf(version) {
    let shapes = grantedShapes.get(version);
    if (shapes === undefined) {
        const byNames = new Map();
        // Drops the entry of collected members, unless it holds members of the same names made since.
        const collected = new FinalizationRegistry(({ key, ref }) => {
            if (byNames.get(key) === ref)
                byNames.delete(key);
        });
        shapes = { bySet: new WeakMap(), byNames, collected };
        grantedShapes.set(version, shapes);
    }
    return shapes;
}
const grantedShapes = new WeakMap();
/**
 * The names a binding of `version` has when its caller's admission on `contract` (its current version) granted
 * `granted` (design §7): `granted` itself at the current version; at an older one, its grantable members granted by
 * name (the current grant decides; a name is one member or one tick across the history), and each of its ticks whose
 * images (`images.ts`) are all granted, none of a removed one (a rename reads back, a split's targets collapse to the
 * old name only when all are granted), and only when every member it gives there is granted (a member moved to another
 * tick takes it away); a member removed since is granted by those ticks that gave it (it is in no current grant; its
 * replacement or mapping serves it). Kept while that history's images, that version and `granted` live: an older
 * consumer's bindings share one set per grant.
 */
export function grantedAt(contract, version, granted) {
    const data = contractData(contract);
    return grantedIn(data, versionIndex(data.versions, version), granted);
}
/** `grantedAt` for the version at `index` of `data`'s history. */
function grantedIn(data, index, granted) {
    const { versions } = data;
    if (index === versions.length - 1 || granted.size === 0)
        return granted;
    // Callers name a version the provider binds: its history has it.
    const version = versions[index];
    const images = imagesAt(data, index);
    let byVersion = grantedAtSets.get(images);
    if (byVersion === undefined) {
        byVersion = new WeakMap();
        grantedAtSets.set(images, byVersion);
    }
    let byGrant = byVersion.get(version);
    if (byGrant === undefined) {
        byGrant = new WeakMap();
        byVersion.set(version, byGrant);
    }
    const known = byGrant.get(granted);
    if (known !== undefined)
        return known;
    const names = new Set();
    // A given member stays given across a history: one the current version does not give is gone.
    const given = versions.at(-1).grantable;
    for (const { name, members } of version.ticks) {
        const now = images.get(name);
        if (now.length === 0 || !now.every((tick) => granted.has(tick)))
            continue;
        // Only when everything it gives here is granted: a member moved to another tick takes the tick away (its own
        // removed members count, as below).
        if (!members.every((member) => !given.has(member) || granted.has(member)))
            continue;
        names.add(name);
        // A member removed since is granted by the ticks granted here that gave it.
        for (const member of members)
            if (!given.has(member))
                names.add(member);
    }
    for (const member of version.grantable)
        if (granted.has(member))
            names.add(member);
    const at = names.size === 0 ? NO_GRANTS : names;
    byGrant.set(granted, at);
    return at;
}
/**
 * Older versions' names by the images they were read through, the version and the granted set, each weakly: the
 * images are one history's (a version is shared by every history evolved from it, and one map may serve several of a
 * history's versions, whose members differ), so an entry goes with its history, its version or its grant.
 */
const grantedAtSets = new WeakMap();
/**
 * The names a binding of `version` granted `granted` on `contract` has (`grantedAt`) as the wire carries them: indexes
 * into that version's `grants`, in a list of the caller's own (a message's lists are its codec's to write, which may be
 * user code). Computed once per version and set, kept while both live, and copied: a copy of 2 indexes allocates 35 B
 * in 6 ns, a walk of the grants into a grown list 200 B in 36 ns.
 */
export function grantIndexes(contract, version, granted) {
    const history = contractData(contract);
    const index = versionIndex(history.versions, version);
    const names = grantedIn(history, index, granted);
    if (names.size === 0)
        return NO_INDEXES;
    const data = history.versions[index];
    let lists = grantIndexLists.get(data);
    if (lists === undefined) {
        lists = new WeakMap();
        grantIndexLists.set(data, lists);
    }
    let indexes = lists.get(names);
    if (indexes === undefined) {
        indexes = [];
        const { grants } = data;
        for (let index = 0; index < grants.length; index++)
            if (names.has(grants[index]))
                indexes.push(index);
        lists.set(names, indexes);
    }
    return indexes.slice();
}
const grantIndexLists = new WeakMap();
/** No indexes: one shared empty list, as before the hot-path pass. */
const NO_INDEXES = [];
/**
 * Members' names in the order links index them: each kind sorted; members without event members share one empty list.
 * Made once per `members` (a version's, or a version's granted to one set of names: every binding of them shares the
 * lists) and kept weakly: gone with its contract.
 */
export function memberOrder(members) {
    let order = memberOrders.get(members);
    if (order === undefined) {
        order = {
            state: [...members.state.keys()].sort(),
            methods: [...members.methods.keys()].sort(),
            events: members.events.size === 0 ? NO_NAMES : [...members.events.keys()].sort(),
        };
        memberOrders.set(members, order);
    }
    return order;
}
const memberOrders = new WeakMap();
/**
 * The names of `version`'s state members, grantable ones included, sorted: what a hold's followed members are indexes
 * into (`hold.follows`, `follow`, ERNDL-1242).
 */
export function sortedState(version) {
    return memberOrder(version.members).state;
}
const NO_NAMES = [];
/** A new contract handle for `data`; the caller states the type-level shape. */
export function createContract(data) {
    const current = data.versions.at(-1);
    const contract = {
        kind: data.kind,
        name: data.name,
        version: current.version,
        fingerprint: current.fingerprint,
    };
    contracts.set(contract, data);
    // The shape is type-level only; every caller states the shape it built.
    return contract;
}
//# sourceMappingURL=contract.js.map