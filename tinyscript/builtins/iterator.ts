// The iteration protocol for the built-ins in bytecode (ECMA-262 7.4): GetIterator, IteratorStep and
// IteratorClose, each read and call a call of the built-in's frame, so a getter, a proxy's trap or an
// iterator written in the program may call back into a built-in, yield its fuel or wait for its host.
// An iterator record is an internal array [iterator, next method].

function iterIsObject(value: unknown): boolean {
    return (typeof value === "object" && value !== null) || typeof value === "function";
}

// GetIteratorFromMethod(obj, method).
function iterFromMethod(items: unknown, method: unknown): unknown[] {
    const iterator = invokeCallback(items, method);
    if (!iterIsObject(iterator)) type_error("Result of the Symbol.iterator method is not an object");
    const next = (iterator as any).next;
    return [iterator, next];
}

// GetIterator(obj, sync).
function iterOpen(items: unknown): unknown[] {
    const method = items === undefined || items === null ? undefined : (items as any)[arr_symbol(-4) as symbol];
    if (method === undefined || method === null) type_error("The value is not iterable");
    requireCallable(method);
    return iterFromMethod(items, method);
}

// IteratorStep(record): the iteration result, an object; the caller reads its done and value.
function iterStep(record: unknown[]): unknown {
    const result = invokeCallback(record[0], record[1]);
    if (!iterIsObject(result)) type_error("Iterator result is not an object");
    return result;
}

// IteratorClose(record, normal completion).
function iterClose(record: unknown[]): void {
    const iterator = record[0];
    const method = (iterator as any).return;
    if (method === undefined || method === null) return;
    requireCallable(method);
    const inner = invokeCallback(iterator, method);
    if (!iterIsObject(inner)) type_error("Iterator result is not an object");
}

// IteratorClose(record, throw completion): what return does or throws is dropped, the error kept.
function iterCloseThrow(record: unknown[], error: unknown): unknown {
    try {
        const iterator = record[0];
        const method = (iterator as any).return;
        if (method !== undefined && method !== null) invokeCallback(iterator, method);
    } catch (ignored) {
        // The original completion wins.
    }
    throw error;
}
