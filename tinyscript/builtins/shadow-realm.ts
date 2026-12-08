// ShadowRealm.prototype.evaluate and importValue, and a WrappedFunction's [[Call]] (the ShadowRealm
// proposal), entered by shadow-realm.c once the receiver is checked. Whatever crosses the boundary is
// wrapped by srWrap (GetWrappedValue): a primitive as it is, a callable as a new WrappedFunction of the
// receiving realm, any other object a TypeError. Every abrupt completion that crosses becomes a
// TypeError of the realm that receives it (sr_error). Realms are their indices, numbers.

// WrappedFunctionCreate: CopyNameAndLength's reads, each of which may run a getter or a Proxy's trap,
// then the WrappedFunction made in realm; its errors are TypeErrors of caller, the running realm.
function srWrapCallable(caller: unknown, realm: unknown, target: unknown): unknown {
    let length = 0;
    let name: unknown;
    try {
        // HasOwnProperty(Target, "length"), then Get(Target, "length").
        if (invokeCallback(undefined, prom_static("Reflect.getOwnPropertyDescriptor"), target, "length") !== undefined) {
            const value = (target as any).length;
            if (typeof value === "number") {
                if (value === Infinity) length = Infinity;
                else if (value > 0) length = value - (value % 1);
            }
        }
        name = (target as any).name;
    } catch (e) {
        throw sr_error(caller, "Wrapping a function across a ShadowRealm's boundary threw");
    }
    return sr_wrap(target, realm, length, name);
}

// GetWrappedValue(realm, value), run in caller.
function srWrap(caller: unknown, realm: unknown, value: unknown): unknown {
    if (value === null || (typeof value !== "object" && typeof value !== "function")) return value;
    if (typeof value !== "function") throw sr_error(caller, "A value that crosses a ShadowRealm's boundary must be a primitive or a function");
    return srWrapCallable(caller, realm, value);
}

// evaluate(sourceText): a source that does not compile is the caller's SyntaxError (sr_eval marks
// failed); the evaluation's abrupt completion a TypeError of the caller's realm.
export function srEvaluate(source: unknown, realm: unknown, caller: unknown): unknown {
    const failed = [false];
    let result: unknown;
    try {
        result = sr_eval(source, realm, false, failed);
    } catch (e) {
        if (failed[0]) throw e;
        throw sr_error(caller, "An error crossed a ShadowRealm's boundary");
    }
    return srWrap(caller, caller, result);
}

// A WrappedFunction's call: its state [target, the caller's realm] and its arguments as a new array,
// each wrapped into the target's realm in place; then the target called with undefined as this.
export function srCall(slots: unknown, args: unknown): unknown {
    const target = (slots as unknown[])[0], caller = (slots as unknown[])[1];
    const list = args as unknown[];
    const inner = sr_realm(target);
    for (let i = 0; i < list.length; i++) list[i] = srWrap(caller, inner, list[i]);
    let result: unknown;
    try {
        result = invokeCallback(undefined, prom_static("Reflect.apply"), target, undefined, list);
    } catch (e) {
        throw sr_error(caller, "An error crossed a ShadowRealm's boundary");
    }
    return srWrap(caller, caller, result);
}

// importValue(specifier, exportName), the specifier no symbol: ToString(specifier) and a TypeError for
// an export name that is no string, both thrown; then the import, whose outcome settles a promise of
// the caller's realm (ShadowRealmImportValue).
export function srImportValue(specifier: unknown, exportName: unknown, realm: unknown, caller: unknown): unknown {
    const text = typeof specifier === "string" ? specifier : `${specifier}`;
    if (typeof exportName !== "string") throw sr_error(caller, "importValue: the export name is not a string");
    let value: unknown;
    try {
        value = srImport(text, exportName, realm, caller);
    } catch (e) {
        return sr_settle(caller, e, true);
    }
    return sr_settle(caller, value, false);
}

// The module of the image the specifier names, compiled as an instance of the realm's own and run, and
// the export read from its exports record and wrapped.
function srImport(specifier: string, exportName: string, realm: unknown, caller: unknown): unknown {
    const text = sr_module(specifier);
    if (text === undefined) throw sr_error(caller, "importValue: no module of the image has that specifier");
    let record: unknown;
    try {
        record = sr_eval(text, realm, true, [false]);
    } catch (e) {
        throw sr_error(caller, "importValue: the module did not compile or its evaluation threw");
    }
    if (!sr_has_export(record, exportName)) throw sr_error(caller, "importValue: the module has no export of that name");
    let value: unknown;
    try {
        value = (record as any)[exportName];
    } catch (e) {
        throw sr_error(caller, "An error crossed a ShadowRealm's boundary");
    }
    return srWrap(caller, caller, value);
}
