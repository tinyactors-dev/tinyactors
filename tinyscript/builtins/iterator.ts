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

// IteratorCloseAll(iters, completion) (joint iteration): each open record of iters closed, the last
// first, and marked null. With a throw completion (throwing) what a close does is dropped and error
// is thrown at the end; with a normal one, the first error a close meets is thrown at the end.
function iterCloseAll(iters: unknown[], error: unknown, throwing: boolean): void {
    let failed = throwing;
    let thrown = error;
    for (let i = iters.length - 1; i >= 0; i--) {
        const record = iters[i] as unknown[];
        if (record === null) continue;
        iters[i] = null;
        try {
            const iterator = record[0];
            const method = (iterator as any).return;
            if (method !== undefined && method !== null) {
                requireCallable(method);
                const inner = invokeCallback(iterator, method);
                if (!failed && !iterIsObject(inner)) type_error("The iterator's return result is not an object");
            }
        } catch (caught) {
            if (!failed) {
                failed = true;
                thrown = caught;
            }
        }
    }
    if (failed) throw thrown;
}

// IfAbruptCloseIterators(error, « input » + iters): iters closed, then input, the error kept.
function iterAbort(iters: unknown[], input: unknown, error: unknown): void {
    try {
        iterCloseAll(iters, error, true);
    } catch (ignored) {
        // The original completion wins.
    }
    iterCloseThrow(input as unknown[], error);
}

// GetIteratorFlattenable(value, reject-strings): an iterator record of an object, its @@iterator's
// iterator or the object itself.
function iterFlattenable(value: unknown): unknown[] {
    if (!iterIsObject(value)) type_error("Iterator.zip: an iterable is not an object");
    const method = (value as any)[arr_symbol(-4) as symbol];
    let iterator = value;
    if (method !== undefined && method !== null) {
        requireCallable(method);
        iterator = invokeCallback(value, method);
        if (!iterIsObject(iterator)) type_error("Result of the Symbol.iterator method is not an object");
    }
    return [iterator, (iterator as any).next];
}

// Iterator.zip(iterables, options) and Iterator.zipKeyed (keyed true): the options and the iterables
// read, each iterator found, the padding made, then a helper whose next and return are iterZipStep
// over the record [mode (0 shortest, 1 longest, 2 strict), iterator records, padding, zipKeyed's keys].
export function iterZip(keyed: unknown, iterables: unknown, options: unknown): unknown {
    if (!iterIsObject(iterables)) type_error("Iterator.zip: iterables must be an object");
    if (options !== undefined && !iterIsObject(options)) type_error("Iterator.zip: options must be an object");
    const name = options === undefined ? undefined : (options as any).mode;
    let mode = 0;
    if (name === "longest") mode = 1;
    else if (name === "strict") mode = 2;
    else if (name !== undefined && name !== "shortest") type_error('Iterator.zip: mode must be "shortest", "longest" or "strict"');
    let option: unknown = undefined;
    if (mode === 1 && options !== undefined) {
        option = (options as any).padding;
        if (option !== undefined && !iterIsObject(option)) type_error("Iterator.zip: padding must be an object");
    }
    const iters: unknown[] = [];
    const keys: unknown[] = [];
    if (keyed === true) {
        const own = invokeCallback(undefined, arr_native("Reflect.ownKeys"), iterables) as unknown[];
        for (let k = 0; k < own.length; k++) {
            const key = own[k];
            try {
                const descriptor = invokeCallback(undefined, arr_native("Reflect.getOwnPropertyDescriptor"), iterables, key) as any;
                let value: unknown = undefined;
                if (descriptor !== undefined && descriptor.enumerable) value = (iterables as any)[key as string];
                if (value !== undefined) {
                    defineResult(iters, iters.length, iterFlattenable(value));
                    defineResult(keys, keys.length, key);
                }
            } catch (error) {
                iterCloseAll(iters, error, true);
            }
        }
    } else {
        const input = iterOpen(iterables);
        for (;;) {
            let value: unknown = undefined;
            try {
                const result = iterStep(input) as any;
                if (result.done) break;
                value = result.value;
            } catch (error) {
                iterCloseAll(iters, error, true);
            }
            try {
                defineResult(iters, iters.length, iterFlattenable(value));
            } catch (error) {
                iterAbort(iters, input, error);
            }
        }
    }
    const count = iters.length;
    const padding: unknown[] = [];
    if (mode === 1) {
        if (option === undefined || keyed === true) {
            for (let i = 0; i < count; i++) {
                let value: unknown = undefined;
                if (option !== undefined) {
                    try {
                        value = (option as any)[keys[i] as string];
                    } catch (error) {
                        iterCloseAll(iters, error, true);
                    }
                }
                defineResult(padding, i, value);
            }
        } else {
            let source: unknown[] = [];
            try {
                source = iterOpen(option);
            } catch (error) {
                iterCloseAll(iters, error, true);
            }
            let reading = true;
            for (let i = 0; i < count; i++) {
                let value: unknown = undefined;
                if (reading) {
                    try {
                        const result = iterStep(source) as any;
                        if (result.done) reading = false;
                        else value = result.value;
                    } catch (error) {
                        iterCloseAll(iters, error, true);
                    }
                }
                defineResult(padding, i, value);
            }
            if (reading) {
                try {
                    iterClose(source);
                } catch (error) {
                    iterCloseAll(iters, error, true);
                }
            }
        }
    }
    const record: unknown[] = [mode, iters, padding, keyed === true ? keys : undefined];
    return iter_helper_make(10, record); // TA_HELPER_ZIP (src/builtin.h)
}

// The zip helper's answer: done completes it, a round suspends it at its yield.
function iterZipAnswer(helper: unknown, value: unknown, done: boolean): unknown {
    iter_helper_state(helper, done ? 3 : 1); // TA_HELPER_COMPLETED, TA_HELPER_SUSPENDED_YIELD
    return iter_result(value, done);
}

// The zip helper's next (a round of IteratorZip's closure) or return (closing true): every open
// iterator closed.
export function iterZipStep(helper: unknown, record: unknown, closing: unknown): unknown {
    const zip = record as unknown[];
    const iters = zip[1] as unknown[];
    try {
        if (closing === true) {
            iterCloseAll(iters, undefined, false);
            return iterZipAnswer(helper, undefined, true);
        }
        const mode = zip[0] as number;
        const padding = zip[2] as unknown[];
        const keys = zip[3] as unknown[];
        const count = iters.length;
        if (count === 0) return iterZipAnswer(helper, undefined, true);
        const results: unknown[] = [];
        for (let i = 0; i < count; i++) {
            const it = iters[i] as unknown[];
            let value: unknown = undefined;
            if (it === null) value = padding[i];
            else {
                let done = false;
                try {
                    const result = iterStep(it) as any;
                    done = !!result.done;
                    if (!done) value = result.value;
                } catch (error) {
                    iters[i] = null;
                    iterCloseAll(iters, error, true);
                }
                if (done) {
                    iters[i] = null;
                    if (mode === 0) {
                        iterCloseAll(iters, undefined, false);
                        return iterZipAnswer(helper, undefined, true);
                    }
                    if (mode === 2) {
                        if (i !== 0) iterCloseAll(iters, arrTypeError("Iterator.zip: the iterables have different lengths"), true);
                        for (let k = 1; k < count; k++) {
                            let over = false;
                            try {
                                over = !!(iterStep(iters[k] as unknown[]) as any).done;
                            } catch (error) {
                                iters[k] = null;
                                iterCloseAll(iters, error, true);
                            }
                            if (!over) iterCloseAll(iters, arrTypeError("Iterator.zip: the iterables have different lengths"), true);
                            iters[k] = null;
                        }
                        return iterZipAnswer(helper, undefined, true);
                    }
                    let open = false;
                    for (let k = 0; k < count; k++) if (iters[k] !== null) open = true;
                    if (!open) return iterZipAnswer(helper, undefined, true);
                    value = padding[i];
                }
            }
            defineResult(results, i, value);
        }
        if (keys === undefined) return iterZipAnswer(helper, results, false);
        const made = invokeCallback(undefined, arr_native("Object.create"), null);
        for (let i = 0; i < count; i++) (made as any)[keys[i] as string] = results[i]; // A fresh null-prototype object: Set defines.
        return iterZipAnswer(helper, made, false);
    } catch (error) {
        iter_helper_state(helper, 3);
        throw error;
    }
}
