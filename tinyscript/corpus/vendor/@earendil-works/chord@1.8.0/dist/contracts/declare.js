// Declarations: `remote(...)` and `local(...)`, the checks every declared version passes, and the reading of
// untyped declaration input. A member is state, a method, a keyed member (local only) or an event; a remote contract
// declares ticks (D149), which give its members and other ticks.
import { CachedMember } from "./cached.js";
import { createContract, } from "./contract.js";
import { fingerprintOf, materialize } from "./fingerprint.js";
import { kindParams } from "./host-kind.js";
import { isMessageData } from "./message.js";
import { checkName } from "./names.js";
import { OrderedMember } from "./ordered.js";
import { readParams } from "./params.js";
import { EventDeclaration, Followed, KeyedMember, Method, QueriesMember } from "./schema.js";
import { snapshotArguments, snapshotSchema } from "./snapshot.js";
import { recordGiven, versionTicks } from "./ticks.js";
/**
 * Declares a remote contract: one shape for every caller (slice 15 §1). Its state, methods and events, and its `ticks`
 * (D149): what an admission may grant, each giving members and other ticks; a member some tick gives exists for a
 * caller only if a granted tick gives it, a member no tick gives is there for everyone admitted. Optionally its
 * `admission`: the schema of the data its provider reads about a caller before the factory runs.
 */
export function remote(name, declaration) {
    // Declaration policy: JavaScript callers reach every check below.
    checkName(name, "A contract name");
    checkKeys(declaration, REMOTE_KEYS, name);
    const { hostAddress } = declaration;
    if (typeof hostAddress !== "function")
        throw new Error(`${name}.hostAddress: expected a function of the params`);
    const { members, followed } = readRemoteMembers(declaration, name);
    const ticks = new Map(entriesOf(declaration.ticks ?? {}, `${name}.ticks`).map(([tick, value]) => [tick, readTick(value, `${name}.ticks.${tick}`)]));
    const { admission } = declaration;
    const admitted = admission === undefined ? undefined : admissionData(admission, `${name}.admission`);
    // The host address gets the checked params of this contract.
    const base = { kind: "remote", name, hostAddress: hostAddress, admission: admitted };
    return declare(base, declaration, members, followed, ticks);
}
const REMOTE_KEYS = ["version", "params", "hostAddress", "admission", "state", "methods", "events", "ticks"];
/**
 * One tick's declaration (declaration policy): `label` absent or a message as data, `gives` absent or a list of names,
 * each once; `gives` sorted (the normal form's order).
 */
export function readTick(value, path) {
    checkKeys(value, ["label", "gives"], path);
    const { label, gives } = value;
    if (label !== undefined && !isMessageData(label)) {
        throw new Error(`${path}.label: expected a message ({ namespace, key, params })`);
    }
    if (gives === undefined)
        return { label, gives: NO_NAMES };
    if (!Array.isArray(gives) || gives.some((name) => typeof name !== "string")) {
        throw new Error(`${path}.gives: expected a list of member and tick names`);
    }
    const names = [...gives].sort();
    for (let index = 1; index < names.length; index++) {
        if (names[index] === names[index - 1])
            throw new Error(`${path}.gives: "${names[index]}" is named twice`);
    }
    return { label, gives: names };
}
const NO_NAMES = [];
/** A remote declaration's members as Chord-owned snapshots, and which state members are followed. */
function readRemoteMembers(declaration, name) {
    const followed = new Set();
    const state = entriesOf(declaration.state ?? {}, `${name}.state`).map(([member, value]) => {
        const path = `${name}.state.${member}`;
        const schema = unfollowed(value, member, followed);
        if (schema instanceof Method)
            throw new Error(`${path}: a method belongs in methods`);
        if (schema instanceof KeyedMember)
            throw new Error(`${path}: keyed members are only in local contracts`);
        if (schema instanceof EventDeclaration)
            throw new Error(`${path}: an event belongs in events`);
        if (schema instanceof QueriesMember)
            throw new Error(`${path}: queries members are only in local contracts`);
        if (schema instanceof OrderedMember)
            throw new Error(`${path}: ordered members are only in local contracts`);
        if (schema instanceof CachedMember)
            throw new Error(`${path}: cached members are only in local contracts`);
        return [member, snapshotSchema(schema, path)];
    });
    const methods = entriesOf(declaration.methods ?? {}, `${name}.methods`).map(([member, method]) => {
        if (!(method instanceof Method))
            throw new Error(`${name}.methods.${member}: expected method(...)`);
        return [member, readMethod(method, `${name}.methods.${member}`)];
    });
    const events = entriesOf(declaration.events ?? {}, `${name}.events`).map(([member, schema]) => {
        if (schema instanceof Method ||
            schema instanceof KeyedMember ||
            schema instanceof EventDeclaration ||
            schema instanceof OrderedMember ||
            schema instanceof CachedMember) {
            throw new Error(`${name}.events.${member}: expected the schema of the event's values`);
        }
        return [member, eventSnapshot(schema, `${name}.events.${member}`)];
    });
    const members = {
        state: new Map(state),
        methods: new Map(methods),
        keyed: new Map(),
        events: new Map(events),
        queries: new Map(),
        ordered: new Map(),
        cached: new Map(),
    };
    return { members, followed };
}
/** A state member's schema without its `listOf`/`whileFollowed` mark, which `followed` records. */
function unfollowed(value, member, followed) {
    if (!(value instanceof Followed))
        return value;
    followed.add(member);
    return value.schema;
}
/**
 * An admission schema as Chord-owned data, with its fingerprint. Declaration policy: JSON only (no `bytes()` leaf), an
 * object whose fields are the admitted data (`granted` is Chord's, slice 15 §1.2).
 */
export function admissionData(schema, path) {
    const snapshot = snapshotSchema(schema, path);
    if (snapshot.bytes)
        throw new Error(`${path}: an admission's value is JSON only (no bytes())`);
    // A schema's normal form is an object of keywords.
    const normal = snapshot.normal;
    if (normal.type !== "object")
        throw new Error(`${path}: an admission's data is an obj(...)`);
    if (normal.properties !== undefined && Object.hasOwn(normal.properties, "granted")) {
        throw new Error(`${path}: "granted" is Chord's: the admitted data has no field of that name`);
    }
    return { schema: snapshot, fingerprint: fingerprintOf(snapshot.normal) };
}
/**
 * Declares a local contract: one flat map of members, where a schema is state, `method(...)` a method,
 * `keyed(schema)` a keyed state member, `event(schema)` an event member, `queries(...)` named queries,
 * `ordered(...)` an ordered member and `cached(...)` the owner's caches (ERNDL-1354).
 */
export function local(name, declaration) {
    // Declaration policy: JavaScript callers reach every check below.
    checkName(name, "A contract name");
    checkKeys(declaration, ["version", "params", "members"], name);
    const state = new Map();
    const methods = new Map();
    const keyed = new Map();
    const events = new Map();
    const queries = new Map();
    const ordered = new Map();
    const cached = new Map();
    const followed = new Set();
    for (const [member, value] of entriesOf(declaration.members, `${name}.members`)) {
        const path = `${name}.members.${member}`;
        if (value instanceof Method)
            methods.set(member, readMethod(value, path));
        else if (value instanceof QueriesMember)
            queries.set(member, readQueries(value, path));
        else if (value instanceof KeyedMember)
            keyed.set(member, keyedSnapshot(value.schema, value.key, path));
        else if (value instanceof EventDeclaration)
            events.set(member, eventSnapshot(value.schema, path));
        else if (value instanceof OrderedMember)
            ordered.set(member, value.data);
        else if (value instanceof CachedMember)
            cached.set(member, value.facts.data);
        else
            state.set(member, snapshotSchema(unfollowed(value, member, followed), path));
    }
    const base = { kind: "local", name, hostAddress: undefined, admission: undefined };
    const members = { state, methods, keyed, events, queries, ordered, cached };
    return declare(base, declaration, members, followed, NO_TICKS);
}
const NO_TICKS = new Map();
/** An event member's snapshot: JSON only (declaration policy: no `bytes()` leaf, events travel as JSON parts). */
export function eventSnapshot(schema, path) {
    const snapshot = snapshotSchema(schema, path);
    if (snapshot.bytes)
        throw new Error(`${path}: an event's values are JSON only (no bytes())`);
    return snapshot;
}
/**
 * A keyed member's snapshot: its schema's and, keyed by a host kind, the kind (declaration policy: a declared one, its
 * name in the member's normal form).
 */
export function keyedSnapshot(schema, key, path) {
    const snapshot = snapshotSchema(schema, path);
    if (key === undefined)
        return snapshot;
    kindParams(key);
    return { ...snapshot, key };
}
/** A `queries` member as Chord-owned snapshots: its items' schema, and each named query's arguments, closed. */
function readQueries(member, path) {
    const args = entriesOf(member.args, `${path}.args`).map(([query, schema]) => [query, queryArguments(schema, `${path}.args.${query}`)]);
    return { item: snapshotSchema(member.item, `${path}.item`), args: new Map(args) };
}
/**
 * A named query's argument schema (a contract's or a private query's): closed, and JSON only (declaration policy: no
 * `bytes()` leaf). Readers with equal arguments share one read, told apart by the arguments' canonical JSON, which
 * writes bytes as an object of their indexes.
 */
export function queryArguments(schema, path) {
    const snapshot = snapshotArguments(schema, path);
    if (snapshot.bytes)
        throw new Error(`${path}: a query's arguments are JSON only (no bytes())`);
    return snapshot;
}
/** One method declaration as Chord-owned snapshots; its arguments must be closed. */
export function readMethod(method, path) {
    return {
        args: snapshotArguments(method.args, `${path}.args`),
        result: snapshotSchema(method.result, `${path}.result`),
    };
}
const NO_GIVEN = new Map();
function declare(base, declaration, members, followed, declared) {
    const { kind, name } = base;
    const { version } = declaration;
    if (!Number.isSafeInteger(version) || version < 1)
        throw new Error(`${name}.version: expected a positive integer`);
    const kinds = new Map();
    checkMembers(members, kinds, (member, memberKind) => memberPath(name, kind, member, memberKind));
    checkTickNames(declared.keys(), kinds, (tick) => `${name}.ticks.${tick}`);
    const params = readParams(entriesOf(declaration.params, `${name}.params`), `${name}.params`);
    const ticks = versionTicks(declared, members, `${name}.ticks`);
    const versions = [materialize(kind, params, version, members, followed, ticks, [])];
    // A local contract has no ticks: nothing is given, nothing to record.
    const given = kind === "local" ? NO_GIVEN : recordGiven(NO_GIVEN, members, ticks.grantable, name);
    return createContract({ ...base, params, versions, kinds, given });
}
/** Records a version's tick names in `kinds`: a name is a member or a tick across the whole history (D149). */
export function checkTickNames(ticks, kinds, path) {
    for (const tick of ticks)
        recordKind(kinds, tick, "tick", path(tick));
}
/** Checks a version's members: a name keeps one kind across the kinds of members and the whole history (`kinds`). */
export function checkMembers({ state, methods, keyed, events, queries, ordered, cached }, kinds, path) {
    const seen = new Set();
    const record = (member, kind) => {
        if (seen.has(member))
            throw new Error(`${path(member, kind)}: "${member}" is declared twice`);
        seen.add(member);
        recordKind(kinds, member, kind, path(member, kind));
    };
    for (const member of queries.keys())
        record(member, "queries");
    for (const member of ordered.keys())
        record(member, "ordered");
    for (const member of cached.keys())
        record(member, "cached");
    for (const member of state.keys())
        record(member, "state");
    for (const member of keyed.keys())
        record(member, "keyed");
    for (const member of events.keys())
        record(member, "event");
    for (const member of methods.keys())
        record(member, "method");
}
function recordKind(kinds, name, kind, path) {
    if (RESERVED_MEMBERS.has(name))
        throw new Error(`${path}: "${name}" is reserved: a reference has it`);
    const known = kinds.get(name);
    if (known !== undefined && known !== kind) {
        const rule = known === "tick" || kind === "tick" ? "a name is a member or a tick, never both" : "its kind never changes";
        throw new Error(`${path}: "${name}" is ${describeKind(known)}; ${rule}`);
    }
    kinds.set(name, kind);
}
/** A name's kind in errors: "a tick", "a state member", "an event member". */
function describeKind(kind) {
    if (kind === "tick")
        return "a tick";
    return `${kind === "event" || kind === "ordered" ? "an" : "a"} ${kind} member`;
}
/**
 * Names a reference has itself (`release`, `granted`, and `state` and `retry` with failures), and `then`, which would
 * make an awaited reference thenable: refused as member and tick names.
 */
const RESERVED_MEMBERS = new Set(["then", "release", "granted", "state", "retry"]);
/** The path of a member in errors: `notes.methods.add`, `game.events.paddle`, `info.members.clear`. */
export function memberPath(base, kind, member, memberKind) {
    if (kind === "local")
        return `${base}.members.${member}`;
    return `${base}.${SECTIONS[memberKind]}.${member}`;
}
/** The section of a remote contract a member of each kind is declared in (keyed members: only local contracts). */
const SECTIONS = {
    state: "state",
    method: "methods",
    keyed: "state",
    event: "events",
    queries: "state",
    ordered: "state",
    cached: "state",
};
/** Refuses a non-object and unknown keys. */
export function checkKeys(source, allowed, path) {
    for (const [key] of entriesOf(source, path)) {
        if (!allowed.includes(key))
            throw new Error(`${path}: unknown key "${key}"`);
    }
}
/** The entries of an object; anything else is refused. */
export function entriesOf(source, path) {
    if (typeof source !== "object" || source === null || Array.isArray(source)) {
        throw new Error(`${path}: expected an object`);
    }
    return Object.entries(source);
}
//# sourceMappingURL=declare.js.map