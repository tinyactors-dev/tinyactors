// Ticks (D149): what a remote contract lets an admission grant. A tick gives members and other ticks, or nothing (a
// tick of its own); a member some tick gives is there for a caller only if a granted tick gives it. This file checks a
// version's declared ticks against its members and computes each tick's closure, records which members ticks give
// across the history (it never changes), maps an older version's ticks to the ones they became (`tickMapping`), and lists
// a contract's ticks (`ticksOf`).
import { contractData, versionIndex, } from "./contract.js";
import { imagesAt } from "./images.js";
/**
 * A version's ticks from their declarations (declaration policy): every name a tick gives is a member of `members` or
 * one of `declared`, and no tick reaches itself through the ticks it gives. Each tick gets its closure (the ticks it
 * grants, itself included) and the members that closure gives. `path` names the ticks in errors (`notes.ticks`).
 */
export function versionTicks(declared, members, path) {
    const { state, methods, events } = members;
    for (const [tick, { gives }] of declared) {
        for (const name of gives) {
            if (!declared.has(name) && !state.has(name) && !methods.has(name) && !events.has(name)) {
                throw new Error(`${path}.${tick}.gives: "${name}" is no member or tick`);
            }
        }
    }
    const closures = new Map();
    for (const tick of declared.keys())
        closureOf(tick, declared, closures, [], path);
    const grantable = new Set();
    const ticks = [...declared.keys()].sort().map((name) => {
        const closure = [...closures.get(name)].sort();
        const given = new Set();
        for (const tick of closure) {
            for (const gives of declared.get(tick).gives)
                if (!declared.has(gives))
                    given.add(gives);
        }
        for (const member of given)
            grantable.add(member);
        const { label, gives } = declared.get(name);
        return { name, label, gives, closure, members: [...given].sort() };
    });
    return { ticks, grantable };
}
/**
 * The ticks `tick` grants, itself included, memoized in `closures`; `walking` is the path that reached it, so a tick
 * met again on it is a cycle (refused, naming the cycle).
 */
function closureOf(tick, declared, closures, walking, path) {
    const known = closures.get(tick);
    if (known !== undefined)
        return known;
    const at = walking.indexOf(tick);
    if (at !== -1) {
        const cycle = [...walking.slice(at), tick].join(" → ");
        throw new Error(`${path}.${walking.at(-1)}.gives: a cycle of ticks (${cycle})`);
    }
    walking.push(tick);
    const closure = new Set([tick]);
    for (const gives of declared.get(tick).gives) {
        if (declared.has(gives))
            for (const reached of closureOf(gives, declared, closures, walking, path))
                closure.add(reached);
    }
    walking.pop();
    closures.set(tick, closure);
    return closure;
}
/**
 * `given` (whether a tick gives each member the history had) with a new version's state members, methods and event
 * members recorded, `grantable` the ones its ticks give. Declaration policy: a member the history had whose answer
 * changed is refused (slice 15 §1.1, D153 Q2: an older consumer's reference type says which members are always there;
 * also through a removal and a re-add, a new base). A member only an unpublished draft had is not in `given`.
 */
export function recordGiven(given, { state, methods, events }, grantable, path) {
    const recorded = new Map(given);
    for (const members of [state, methods, events]) {
        for (const member of members.keys()) {
            const now = grantable.has(member);
            const was = recorded.get(member);
            if (was === undefined)
                recorded.set(member, now);
            else if (was !== now) {
                const what = was ? "no tick gives it any more" : "a tick gives it now";
                throw new Error(`${path}: "${member}" ${what}: whether a member is given never changes across a history (a new base)`);
            }
        }
    }
    return recorded;
}
/**
 * Maps tick names written at `fromVersion` of `contract`'s history to its current version's: each tick of that version
 * to the ticks it became (itself, its new name, a split's targets; none when removed). A name the map lacks was no tick
 * at that version. `undefined` for a version the history lacks (newer than the contract, or before its base). Pure,
 * from the history (composed on first use and kept, `images.ts`); for data that names ticks (a grant row written at an
 * older version).
 */
export function tickMapping(contract, fromVersion) {
    const data = contractData(contract);
    return imagesAt(data, versionIndex(data.versions, fromVersion));
}
/** The ticks of `contract`'s current version, sorted by name: each with its label (if declared) and what it gives. */
export function ticksOf(contract) {
    return contractData(contract).versions.at(-1).ticks;
}
//# sourceMappingURL=ticks.js.map