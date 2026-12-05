// A message as data (decision "Messages and languages in the app kit" (4)): a message's namespace, key and parameters,
// which each client renders in its own language, its schema, and the check of one plugin code hands Chord. Declared
// here, below the data layer, because a contract holds messages too: a tick's label is one (decisions "Flag labels are
// messages", D149); a denial carries one (slice 15 §2).
import { arr, bool, nul, num, obj, str, union } from "./schema.js";
/** The schema of a message as data, for contract members (`notice: union([MessageSchema, nul()])`). */
export const MessageSchema = obj({
    namespace: str(),
    key: str(),
    params: arr(union([str(), num(), bool(), nul()])),
});
/**
 * Whether `value` is a message as data, as `MessageSchema` checks it, and stricter: its fields are its own data, not
 * inherited or accessors. For one plugin code hands Chord, unchecked by types (a tick's label, a denial's message).
 * Shape first: a plain object (no list, no bytes: JSON would send them as a list) of three own fields, then the
 * parameters, each an own slot holding a string, a finite number, a boolean or null: an object of other fields is
 * refused unread. Needs no context: nothing is compiled.
 */
export function isMessageData(value) {
    if (typeof value !== "object" || value === null || Array.isArray(value) || ArrayBuffer.isView(value))
        return false;
    if (Object.keys(value).length !== 3)
        return false;
    const namespace = ownData(value, "namespace");
    const key = ownData(value, "key");
    const params = ownData(value, "params");
    if (typeof namespace !== "string" || typeof key !== "string" || !Array.isArray(params))
        return false;
    for (let index = 0; index < params.length; index++) {
        // An own slot: a hole, or a value only the prototype has, is no parameter.
        if (!Object.hasOwn(params, index))
            return false;
        const param = params[index];
        if (param !== null && typeof param !== "string" && typeof param !== "boolean" && !Number.isFinite(param)) {
            return false;
        }
    }
    return true;
}
/** `value`'s own enumerable data field `field`, `undefined` when it has none (inherited, an accessor). */
function ownData(value, field) {
    const own = Object.getOwnPropertyDescriptor(value, field);
    return own?.enumerable === true ? own.value : undefined;
}
//# sourceMappingURL=message.js.map