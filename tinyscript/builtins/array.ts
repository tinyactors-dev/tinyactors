// Array built-ins in bytecode (ECMA-262 23.1) for what the C paths leave: a receiver that is a
// Proxy, a getter or setter on the way, a species of the program's, a generic array-like. Each Get,
// Set and call is a call of this frame, so a trap or a getter may call back into a built-in, yield
// its fuel or wait for its host. An entry point takes every parameter as unknown: C passes tagged
// values.

// ToLength(value).
function arrToLength(value: unknown): number {
    const number = +(value as number);
    if (!(number > 0)) return 0;
    if (number >= 9007199254740991) return 9007199254740991;
    return number - (number % 1);
}

// CreateDataPropertyOrThrow(target, key, value): a Proxy's defineProperty trap through
// Reflect.defineProperty, anything else in C.
function arrDefine(target: unknown, key: unknown, value: unknown): void {
    if (arr_kind(target) !== 23) { // TA_PROXY (src/internal.h)
        defineResult(target, key, value);
        return;
    }
    const descriptor: any = {};
    descriptor.value = value;
    descriptor.writable = true;
    descriptor.enumerable = true;
    descriptor.configurable = true;
    if (!invokeCallback(undefined, arr_native("Reflect.defineProperty"), target, key, descriptor))
        type_error("Cannot define the property");
}

// %ArrayIteratorPrototype%.next (23.1.5.1) over a Proxy or an array-like whose length is a getter:
// the index read before the length, and set to the next before the element is read. answer is 1 for
// next()'s iteration result, 2 for a for-of's value or done marker.
export function arrIterStep(iterator: unknown, answer: unknown): unknown {
    const source = arr_iter_read(iterator, 0) as any;
    const index = arr_iter_read(iterator, 1) as number;
    const length = arrToLength(source.length);
    if (index >= length) {
        arr_iter_write(iterator, 3, undefined);
        return arr_iter_answer(iterator, answer);
    }
    arr_iter_write(iterator, 1, index + 1);
    const kind = arr_iter_read(iterator, 2) as number;
    if (kind === 1) {
        arr_iter_write(iterator, 2, index);
    } else {
        const value = source[index];
        arr_iter_write(iterator, 2, kind === 3 ? [index, value] : value);
    }
    return arr_iter_answer(iterator, answer);
}

// AsyncIteratorClose(record, normal completion): return called and its result awaited.
async function arrAsyncClose(record: unknown[]): Promise<undefined> {
    const iterator = record[0];
    const method = (iterator as any).return;
    if (method === undefined || method === null) return undefined;
    requireCallable(method);
    const inner = await invokeCallback(iterator, method);
    if (!iterIsObject(inner)) type_error("Iterator result is not an object");
    return undefined;
}

// AsyncIteratorClose(record, throw completion): the error kept whatever return does.
async function arrAsyncCloseThrow(record: unknown[], error: unknown): Promise<undefined> {
    try {
        const iterator = record[0];
        const method = (iterator as any).return;
        if (method !== undefined && method !== null) await invokeCallback(iterator, method);
    } catch (ignored) {
        // The original completion wins.
    }
    throw error;
}

// Array.fromAsync(asyncItems, mapfn, thisArg) (sec-array.fromasync), C its this value. A sync
// iterator is stepped as CreateAsyncFromSyncIterator steps it: each value awaited, a rejected value
// closing the iterator.
export async function arrFromAsync(constructor: unknown, items: unknown, mapfn: unknown, thisArg: unknown): Promise<unknown> {
    const mapping = mapfn !== undefined;
    if (mapping) requireCallable(mapfn);
    if (items === undefined || items === null) type_error("Array.fromAsync: the items are null or undefined");
    let method = (items as any)[arr_symbol(-1) as symbol];
    let sync = false;
    if (method === undefined || method === null) {
        method = (items as any)[arr_symbol(-4) as symbol];
        sync = method !== undefined && method !== null;
        if (!sync) method = undefined;
    }
    if (method !== undefined) {
        const made = arr_is_constructor(constructor) ? new (constructor as any)() : [];
        requireCallable(method);
        const record = iterFromMethod(items, method);
        for (let k = 0; ; k++) {
            if (k >= 9007199254740991) {
                const error = arrTypeError("Array.fromAsync: too many elements");
                if (sync) iterCloseThrow(record, error);
                await arrAsyncCloseThrow(record, error);
            }
            let result = invokeCallback(record[0], record[1]);
            if (!sync) result = await result;
            if (!iterIsObject(result)) type_error("Iterator result is not an object");
            if ((result as any).done) {
                made.length = k;
                return made;
            }
            let value = (result as any).value;
            if (sync) {
                try {
                    value = await value;
                } catch (error) {
                    iterCloseThrow(record, error);
                }
            }
            if (mapping) {
                try {
                    value = await invokeCallback(thisArg, mapfn, value, k);
                } catch (error) {
                    if (sync) iterCloseThrow(record, error);
                    await arrAsyncCloseThrow(record, error);
                }
            }
            try {
                arrDefine(made, k, value);
            } catch (error) {
                if (sync) iterCloseThrow(record, error);
                await arrAsyncCloseThrow(record, error);
            }
        }
    }
    const like = items as any; // ToObject: a primitive's reads go through its wrapper.
    const length = arrToLength(like.length);
    let made: any;
    if (arr_is_constructor(constructor)) made = new (constructor as any)(length);
    else {
        if (length > 4294967295) arr_range_error("Invalid array length");
        made = [];
    }
    for (let k = 0; k < length; k++) {
        let value = await like[k];
        if (mapping) value = await invokeCallback(thisArg, mapfn, value, k);
        arrDefine(made, k, value);
    }
    made.length = length;
    return made;
}

// A TypeError to keep before a close: type_error throws, so it is caught.
function arrTypeError(message: unknown): unknown {
    try {
        type_error(message);
    } catch (error) {
        return error;
    }
    return undefined;
}
