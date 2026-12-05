// Params and identity: the checked params of a get, their key, and the in-process identity of an object.
import { contractData } from "../contracts/contract.js";
import { addressKey } from "../contracts/host-kind.js";
import { joinKey } from "../contracts/params.js";
import { check, validatorFor } from "./validator.js";
/**
 * Checks `raw` against the contract's params with one compiled closed-object check (`invalid/params` on failure) and
 * returns the caller's own object with its key: the field values in declared order, each escaped, joined with `|`.
 */
export function checkParams(contract, raw, context) {
    const { params } = contractData(contract);
    check(validatorFor(params, context), raw, "params", context);
    // The check above establishes the params type.
    const checked = raw;
    return { params: checked, key: joinKey(params.fields.map((field) => String(checked[field]))) };
}
/** The in-process identity of an object: `name|key|principalKey`, each part escaped; `local` has no principal. */
export function identityKey(contract, key, ...principalKey) {
    return joinKey([contract.name, key, ...principalKey]);
}
/**
 * An address from a kind's name and params as a hold names it or a `hostAddress` returned it: the params checked
 * against the kind's with one compiled closed-object check (`invalid/host_address` on failure), the key computed.
 */
export function checkAddress(kind, params, raw, context) {
    check(validatorFor(params, context), raw, "host_address", context);
    // The check above establishes a flat record of the kind's scalar fields.
    const values = raw;
    return { kind, params: values, key: addressKey(kind, params, values) };
}
//# sourceMappingURL=params.js.map