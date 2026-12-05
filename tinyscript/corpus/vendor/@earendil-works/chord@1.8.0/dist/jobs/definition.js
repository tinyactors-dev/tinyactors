// Job definitions (§15): `defineJob(name, …)`, the checks of a declaration, and the types of what a run ends with.
import { checkKeys, entriesOf } from "../contracts/declare.js";
import { checkName, hash64 } from "../contracts/internal.js";
import { snapshotArguments, snapshotSchema } from "../contracts/snapshot.js";
/** Declares a job: owned work a call starts that outlives it (§15). */
export function defineJob(name, options) {
    // Declaration policy: JavaScript callers reach every check below.
    checkName(name, "A job name");
    checkKeys(options, ["version", "args", "result", "state", "concurrency", "accepts", "persist"], name);
    const { version, state, concurrency, accepts, persist } = options;
    if (!Number.isSafeInteger(version) || version < 1)
        throw new Error(`${name}.version: expected a positive integer`);
    const args = snapshotArguments(options.args, `${name}.args`);
    if (args.bytes)
        throw new Error(`${name}.args: job arguments are JSON (running carries them); no bytes()`);
    const result = snapshotSchema(options.result, `${name}.result`);
    if (state?.keyed)
        throw new Error(`${name}.state: expected a singleton document definition`);
    if (persist !== undefined)
        checkPersistence(persist, state, result, name);
    if (concurrency !== undefined && !(Number.isSafeInteger(concurrency) && concurrency > 0)) {
        throw new Error(`${name}.concurrency: expected a positive integer`);
    }
    if (accepts !== undefined)
        checkJobAccepts(accepts, version, `${name}.accepts`);
    const fingerprint = hash64(JSON.stringify({ args: args.normal, result: result.normal, state: state?.fingerprint ?? null }));
    return new JobDefinition(name, version, args, result, state, concurrency, accepts ?? {}, persist, fingerprint);
}
/** A persisted job's declaration: a resume rule, a persisted state document (if any), a JSON-only result. */
function checkPersistence(persist, state, result, name) {
    checkKeys(persist, ["resume"], `${name}.persist`);
    const { resume } = persist;
    if (resume !== "rerun" && resume !== "abandon")
        throw new Error(`${name}.persist.resume: expected "rerun" or "abandon"`);
    if (state !== undefined && !state.persist) {
        throw new Error(`${name}.state: a persisted job's state is a persisted document (persist: true)`);
    }
    if (result.bytes)
        throw new Error(`${name}.result: a persisted job's result is JSON (it is stored); no bytes()`);
}
/** Checks an accepts table's shape: older versions only, each with an `args` and a `result` function. */
function checkJobAccepts(accepts, version, path) {
    for (const [key, adapter] of entriesOf(accepts, path)) {
        const older = Number(key);
        if (!Number.isSafeInteger(older) || older < 1 || older >= version) {
            throw new Error(`${path}[${key}]: not an older version`);
        }
        checkKeys(adapter, ["args", "result"], `${path}[${key}]`);
        const { args, result } = adapter;
        if (typeof args !== "function")
            throw new Error(`${path}[${key}].args: expected a function`);
        if (typeof result !== "function")
            throw new Error(`${path}[${key}].result: expected a function`);
    }
}
/** A declared job; `A`, `R` and `S` are its args, result and state document (`undefined` without one). */
export class JobDefinition {
    name;
    version;
    /** The args schema, Chord's copy; its compiled check is cached by this snapshot. */
    args;
    result;
    state;
    concurrency;
    /** The older versions' mappings, checked at declaration; slice 7 maps older runs with them. */
    accepts;
    /** How its runs persist; `undefined` for a job in memory. */
    persist;
    /** `hash64` of its args', result's and state's normal forms: a stored run of another fingerprint is blocked. */
    fingerprint;
    constructor(name, version, args, result, state, concurrency, accepts, persist, fingerprint) {
        this.name = name;
        this.version = version;
        this.args = args;
        this.result = result;
        this.state = state;
        this.concurrency = concurrency;
        this.accepts = accepts;
        this.persist = persist;
        this.fingerprint = fingerprint;
    }
}
//# sourceMappingURL=definition.js.map