// Invoke(V, P) with no arguments (ECMA-262 7.3.21), and %IteratorPrototype%[@@dispose]
// (27.1.4.15): Object.prototype.toLocaleString is Invoke(this, "toString"), Date.prototype.toJSON
// Invoke(O, "toISOString"). A getter, a Proxy's trap or the method itself runs as a call of this
// frame, so it may call back into a built-in, yield its fuel or wait for its host.

export function invoke(value: unknown, key: unknown): unknown {
    if (value === undefined || value === null) type_error("Cannot read a method of null or undefined");
    const method = (value as any)[key as PropertyKey]; // GetV(V, P)
    requireCallable(method);
    return invokeCallback(value, method);
}

export function dispose(self: unknown): unknown {
    if (self === undefined || self === null) type_error("Cannot read the return method of null or undefined");
    const method = (self as any).return; // GetMethod(O, "return")
    if (method === undefined || method === null) return undefined;
    requireCallable(method);
    invokeCallback(self, method);
    return undefined;
}

export async function asyncDispose(self: unknown): Promise<undefined> {
    if (self === undefined || self === null) type_error("Cannot read the return method of null or undefined");
    const method = (self as any).return; // GetMethod(O, "return"), its abrupt completion a rejection
    if (method === undefined || method === null) return undefined;
    requireCallable(method);
    await invokeCallback(self, method); // PromiseResolve(%Promise%, result), then undefined
    return undefined;
}
