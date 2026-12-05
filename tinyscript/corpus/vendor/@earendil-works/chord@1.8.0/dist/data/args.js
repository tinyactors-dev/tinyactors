// Arguments: a provider's binding (its dispatch table per accepted version) and the per-call argument check.
import { checkAccepts } from "../contracts/accepts.js";
import { contractData } from "../contracts/contract.js";
import { ChordError, invalid } from "./errors.js";
import { check, validatorFor } from "./validator.js";
/**
 * Binds a contract and the app's accepts table (validated once, kept as it is) into a provider. Builds the dispatch
 * table: accepted version -> method -> schema and mapping; nothing is compiled yet.
 */
export function bindProvider(contract, accepts) {
    const { versions: accepted } = checkAccepts(contract, accepts);
    const { versions } = contractData(contract);
    const current = versions.at(-1);
    // checkAccepts established this shape.
    const mappings = accepts;
    const table = new Map([[current.version, dispatchEntries(current, undefined)]]);
    let replaces = false;
    for (const { version } of accepted) {
        const data = versions.find((candidate) => candidate.version === version);
        const entries = dispatchEntries(data, mappings[version]?.methods);
        for (const entry of entries.values())
            if (entry.kind === "call")
                replaces = true;
        table.set(version, entries);
    }
    const provider = { contract, accepted, accepts, replaces };
    dispatchTables.set(provider, table);
    return provider;
}
/**
 * Whether `provider` binds a consumer of `version` with `fingerprint`: its current version and fingerprint, or a
 * version it accepts with the fingerprint its own history computes (R6, Q10).
 */
export function binds(provider, version, fingerprint) {
    const { contract } = provider;
    if (version === contract.version)
        return fingerprint === contract.fingerprint;
    return provider.accepted.some((accepted) => accepted.version === version && accepted.fingerprint === fingerprint);
}
const dispatchTables = new WeakMap();
function dispatchEntries(version, mappings) {
    const entries = new Map();
    for (const [member, { args }] of version.members.methods) {
        const mapping = mappings !== undefined && Object.hasOwn(mappings, member) ? mappings[member] : undefined;
        entries.set(member, dispatchEntry(args, mapping));
    }
    return entries;
}
function dispatchEntry(args, mapping) {
    if (mapping === "refuse")
        return { kind: "refuse" };
    if (mapping?.call !== undefined) {
        return { kind: "call", args, call: mapping.call, validator: undefined };
    }
    return { kind: "method", args, mapArgs: mapping?.args, mapResult: mapping?.result, validator: undefined };
}
/**
 * Checks a call's arguments against the provider's schema for the caller's bound version: three map lookups, one
 * compiled check, at most one direct mapping old -> current (never for current-version calls). A method without
 * arguments gets `null` (its internal and wire form). Unknown method: `invalid/member`; version not accepted or refused: `contract_mismatch`.
 */
export function checkArgs(provider, method, raw, boundVersion, context) {
    const name = provider.contract.name;
    const methods = dispatchTables.get(provider).get(boundVersion);
    if (methods === undefined) {
        throw new ChordError({ code: "contract_mismatch", message: `${name} v${boundVersion} is not accepted` });
    }
    const entry = methods.get(method);
    if (entry === undefined)
        throw invalid("member", `${name} v${boundVersion} has no method "${method}"`);
    if (entry.kind === "refuse") {
        throw new ChordError({ code: "contract_mismatch", message: `${name} v${boundVersion} refuses "${method}"` });
    }
    entry.validator ??= validatorFor(entry.args, context);
    check(entry.validator, raw, "args", context);
    // The check above establishes the argument type; mapping output is trusted.
    const args = raw;
    if (entry.kind === "call")
        return { kind: "call", args, call: entry.call };
    return {
        kind: "method",
        args: (entry.mapArgs === undefined ? args : entry.mapArgs(args)),
        result: entry.mapResult,
    };
}
//# sourceMappingURL=args.js.map