// Accepted versions: the older versions a provider still serves, with the direct mappings their edits require.
import { contractData, } from "./contract.js";
import { checkKeys, entriesOf } from "./declare.js";
/**
 * Validates an accepts table without calling any mapping: known older versions only, exactly the required mappings
 * with the right shapes. Fails with an Error naming the path (`notes accepts[1].methods.add`).
 */
export function checkAccepts(contract, accepts) {
    const data = contractData(contract);
    // Declaration policy: JavaScript callers reach every check below.
    const versions = entriesOf(accepts, `${data.name} accepts`).map(([key, mappings]) => {
        const path = `${data.name} accepts[${key}]`;
        const index = data.versions.findIndex(({ version }) => String(version) === key);
        if (index === -1 || index === data.versions.length - 1)
            throw new Error(`${path}: not an older version`);
        checkMappings(mappings, needs(data, index), path);
        const { version, fingerprint } = data.versions[index];
        return { version, fingerprint };
    });
    return { versions };
}
function needs(data, index) {
    const old = data.versions[index].members;
    const now = data.versions.at(-1).members;
    const changes = new Set(data.versions.slice(index + 1).flatMap((version) => version.changes.map(changeKey)));
    const changed = (...change) => changes.has(changeKey(change));
    const state = new Map();
    const methods = new Map();
    const keyed = new Map();
    const events = new Map();
    // A removed event needs no mapping: an older consumer receives none of it.
    for (const member of old.events.keys()) {
        if (now.events.has(member) && changed(member, "event"))
            events.set(member, "changed");
    }
    for (const [member, { key }] of old.keyed) {
        const current = now.keyed.get(member);
        if (current === undefined)
            keyed.set(member, "removed");
        else if (current.key?.kind !== key?.kind)
            keyed.set(member, "rekeyed");
        else if (changed(member, "keyed"))
            keyed.set(member, "changed");
    }
    for (const member of old.state.keys()) {
        if (!now.state.has(member))
            state.set(member, "removed");
        else if (changed(member, "state"))
            state.set(member, "changed");
    }
    for (const member of old.methods.keys()) {
        const args = changed(member, "args");
        const result = changed(member, "result");
        if (!now.methods.has(member))
            methods.set(member, { kind: "removed" });
        else if (args || result)
            methods.set(member, { kind: "changed", args, result });
    }
    return { state, methods, keyed, events };
}
function changeKey(change) {
    return JSON.stringify(change);
}
function checkMappings(mappings, needs, path) {
    checkKeys(mappings, ["state", "methods", "keyed", "events"], path);
    const { state, methods, keyed, events } = mappings;
    checkSection(state, needs.state, `${path}.state`, checkStateMapping);
    checkSection(events, needs.events, `${path}.events`, checkEventMapping);
    checkSection(methods, needs.methods, `${path}.methods`, checkMethodMapping);
    checkSection(keyed, needs.keyed, `${path}.keyed`, checkKeyedMapping);
}
/** Exactly the needed keys: no missing and no unnecessary mapping; absent only when nothing is needed. */
function checkSection(section, needs, path, check) {
    const mappings = new Map(section === undefined ? [] : entriesOf(section, path));
    for (const key of mappings.keys())
        if (!needs.has(key))
            throw new Error(`${path}.${key}: unnecessary mapping`);
    for (const [key, need] of needs) {
        if (!mappings.has(key))
            throw new Error(`${path}.${key}: missing mapping`);
        check(mappings.get(key), need, `${path}.${key}`);
    }
}
function checkStateMapping(mapping, need, path) {
    if (typeof mapping === "function" || (need === "removed" && mapping === "refuse"))
        return;
    throw new Error(`${path}: expected ${need === "removed" ? 'a function or "refuse"' : "a function"}`);
}
function checkEventMapping(mapping, _need, path) {
    if (typeof mapping !== "function" && mapping !== "refuse")
        throw new Error(`${path}: expected a function or "refuse"`);
}
function checkKeyedMapping(mapping, need, path) {
    if (mapping === "refuse" || (need === "changed" && typeof mapping === "function"))
        return;
    const because = need === "rekeyed" ? " (its key kind changed: a value mapping cannot map keys)" : "";
    throw new Error(`${path}: expected ${need === "changed" ? 'a function or "refuse"' : '"refuse"'}${because}`);
}
function checkMethodMapping(mapping, need, path) {
    if (mapping === "refuse")
        return;
    checkKeys(mapping, ["args", "result", "call"], path);
    const { args, result, call } = mapping;
    if (call !== undefined || need.kind === "removed") {
        if (typeof call !== "function" || args !== undefined || result !== undefined) {
            throw new Error(`${path}: expected { call } or "refuse"`);
        }
        return;
    }
    checkSide(args, need.args, `${path}.args`);
    checkSide(result, need.result, `${path}.result`);
}
function checkSide(mapping, needed, path) {
    if (!needed && mapping !== undefined)
        throw new Error(`${path}: unnecessary mapping`);
    if (needed && mapping === undefined)
        throw new Error(`${path}: missing mapping`);
    if (needed && typeof mapping !== "function")
        throw new Error(`${path}: expected a function`);
}
//# sourceMappingURL=accepts.js.map