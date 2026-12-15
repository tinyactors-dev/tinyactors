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

// GetIteratorFlattenable(value, reject-primitives, or iterate-string-primitives when strings is
// true): an iterator record of an object, its @@iterator's iterator or the object itself.
function iterFlattenable(value: unknown, strings: boolean): unknown[] {
    if (!iterIsObject(value) && !(strings && typeof value === "string")) type_error("The value is not an object");
    const method = (value as any)[arr_symbol(-4) as symbol];
    let iterator = value;
    if (method !== undefined && method !== null) {
        requireCallable(method);
        iterator = invokeCallback(value, method);
    }
    if (!iterIsObject(iterator)) type_error("Result of the Symbol.iterator method is not an object");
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
                    defineResult(iters, iters.length, iterFlattenable(value, false));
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
                defineResult(iters, iters.length, iterFlattenable(value, false));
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

// A helper's answer: done completes it, a value suspends it at its yield.
function iterAnswer(helper: unknown, value: unknown, done: boolean): unknown {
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
            return iterAnswer(helper, undefined, true);
        }
        const mode = zip[0] as number;
        const padding = zip[2] as unknown[];
        const keys = zip[3] as unknown[];
        const count = iters.length;
        if (count === 0) return iterAnswer(helper, undefined, true);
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
                        return iterAnswer(helper, undefined, true);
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
                        return iterAnswer(helper, undefined, true);
                    }
                    let open = false;
                    for (let k = 0; k < count; k++) if (iters[k] !== null) open = true;
                    if (!open) return iterAnswer(helper, undefined, true);
                    value = padding[i];
                }
            }
            defineResult(results, i, value);
        }
        if (keys === undefined) return iterAnswer(helper, results, false);
        const made = invokeCallback(undefined, arr_native("Object.create"), null);
        for (let i = 0; i < count; i++) (made as any)[keys[i] as string] = results[i]; // A fresh null-prototype object: Set defines.
        return iterAnswer(helper, made, false);
    } catch (error) {
        iter_helper_state(helper, 3);
        throw error;
    }
}

// An iterator helper's record (iter_helper_make's): [kind (TA_HELPER_MAP ... TA_HELPER_WINDOWS,
// src/builtin.h), the underlying iterator record (null once chunks or windows exhausted it), the
// function, or the limit left (take, drop) or the size (chunks; windows', negative for
// "allow-partial"), the counter, the inner iterator record (flatMap, concat; undefined between
// two), the buffer (chunks, windows) or concat's items (each iterable and its method), concat's
// next item].

// ToIntegerOrInfinity of a take's or drop's limit already a Number: a RangeError for NaN, a negative
// limit or one past 2^53 - 1.
function iterLimit(number: number): number {
    if (number !== number) arr_range_error("The limit must be a number that is not negative");
    const integer = number === Infinity || number === -Infinity ? number : number - (number % 1);
    if (integer < 0 || (integer > 9007199254740991 && integer !== Infinity)) arr_range_error("The limit must be a number that is not negative");
    return integer + 0;
}

// Iterator.prototype.map, filter, take, drop, flatMap, chunks and windows (kind, TA_HELPER_*): the
// receiver and the arguments checked, an argument refused closing the receiver with its error, then
// GetIteratorDirect and the helper.
export function iterHelper(kind: unknown, self: unknown, first: unknown, second: unknown): unknown {
    if (!iterIsObject(self)) type_error("Iterator.prototype method called on a value that is not an object");
    let option: unknown = first;
    try {
        if (kind === 3 || kind === 4) {
            if (typeof first === "bigint") type_error("Cannot convert a BigInt to a number");
            option = iterLimit(+(first as number));
        } else if (kind === 8 || kind === 9) {
            if (typeof first !== "number" || first - first !== 0 || first % 1 !== 0) type_error("The size must be an integral number");
            const size = first as number;
            if (size < 1 || size > 4294967295) arr_range_error("The size must be an integer from 1 to 2^32 - 1");
            if (kind === 9 && second !== undefined && second !== "only-full") {
                if (second !== "allow-partial") type_error('undersized must be "only-full" or "allow-partial"');
                option = -size;
            }
        } else if (typeof first !== "function") type_error("The iterator helper's argument is not a function");
    } catch (error) {
        iterCloseThrow([self, undefined], error);
    }
    const iterated: unknown[] = [self, (self as any).next];
    const record: unknown[] = [kind, iterated, option, 0, undefined, [], 0];
    return iter_helper_make(kind, record);
}

// Iterator.concat(...items): each item an object whose @@iterator is callable; a helper over them.
export function iterConcat(items: unknown): unknown {
    const list = items as unknown[];
    const pairs: unknown[] = [];
    for (let i = 0; i < list.length; i++) {
        const item = list[i];
        if (!iterIsObject(item)) type_error("Iterator.concat: an item is not an object");
        const method = (item as any)[arr_symbol(-4) as symbol];
        if (method === undefined || method === null) type_error("Iterator.concat: an item is not iterable");
        requireCallable(method);
        defineResult(pairs, pairs.length, item);
        defineResult(pairs, pairs.length, method);
    }
    const record: unknown[] = [6, null, undefined, 0, undefined, pairs, 0];
    return iter_helper_make(6, record); // TA_HELPER_CONCAT
}

// Iterator.from(value): GetIteratorFlattenable(value, iterate-string-primitives), its iterator
// itself when %Iterator.prototype% (prototype) is on its chain, else a wrapper of its record.
export function iterFrom(value: unknown, prototype: unknown): unknown {
    if (typeof value !== "string" && !iterIsObject(value)) type_error("Iterator.from requires an object or a string");
    const record = iterFlattenable(value, true);
    if (invokeCallback(prototype, arr_native("Object.prototype.isPrototypeOf"), record[0])) return record[0];
    return iter_helper_make(7, record); // TA_HELPER_WRAP
}

// %WrapForValidIteratorPrototype%'s next, or return (closing true), over the wrapped record.
export function iterWrapStep(record: unknown, closing: unknown): unknown {
    const wrapped = record as unknown[];
    const iterator = wrapped[0];
    if (closing !== true) return invokeCallback(iterator, wrapped[1]);
    const method = (iterator as any).return;
    if (method === undefined || method === null) return iter_result(undefined, true);
    requireCallable(method);
    return invokeCallback(iterator, method);
}

// The next value of concat's items, or the record itself when they are exhausted.
function iterConcatNext(helper: unknown[]): unknown {
    const pairs = helper[5] as unknown[];
    for (;;) {
        let inner = helper[4] as unknown[];
        if (inner === undefined) {
            const index = helper[6] as number;
            if (index >= pairs.length) return helper;
            helper[6] = index + 2;
            const iterator = invokeCallback(pairs[index], pairs[index + 1]);
            if (!iterIsObject(iterator)) type_error("Result of the Symbol.iterator method is not an object");
            inner = [iterator, (iterator as any).next];
            helper[4] = inner;
        }
        const result = iterStep(inner) as any;
        if (!result.done) return result.value;
        helper[4] = undefined;
    }
}

// The next value of flatMap: the inner iterator's, a new one made from the next mapped value when it
// is exhausted; or the record itself when the underlying iterator is.
function iterFlatMapNext(helper: unknown[]): unknown {
    const iterated = helper[1] as unknown[];
    for (;;) {
        let inner = helper[4] as unknown[];
        if (inner === undefined) {
            const result = iterStep(iterated) as any;
            if (result.done) return helper;
            const value = result.value;
            const counter = helper[3] as number;
            helper[3] = counter + 1;
            try {
                inner = iterFlattenable(invokeCallback(undefined, helper[2], value, counter), false);
            } catch (error) {
                iterCloseThrow(iterated, error);
            }
            helper[4] = inner;
        }
        let done = false;
        let value: unknown = undefined;
        try {
            const result = iterStep(inner) as any;
            done = !!result.done;
            if (!done) value = result.value;
        } catch (error) {
            iterCloseThrow(iterated, error);
        }
        if (!done) return value;
        helper[4] = undefined;
    }
}

// The helper's next value, or the record itself when it is done.
function iterHelperNext(helper: unknown[]): unknown {
    const kind = helper[0] as number;
    if (kind === 6) return iterConcatNext(helper);
    const iterated = helper[1] as unknown[];
    if (iterated === null) return helper;
    if (kind === 5) return iterFlatMapNext(helper);
    if (kind === 3) {
        const remaining = helper[2] as number;
        if (remaining === 0) {
            iterClose(iterated);
            return helper;
        }
        if (remaining !== Infinity) helper[2] = remaining - 1;
    } else if (kind === 4) {
        for (let remaining = helper[2] as number; remaining > 0;) {
            if (remaining !== Infinity) remaining--;
            helper[2] = remaining;
            if ((iterStep(iterated) as any).done) return helper;
        }
    }
    for (;;) {
        const result = iterStep(iterated) as any;
        if (result.done) {
            if (kind === 8 || kind === 9) { // What is left of a chunk, or an undersized window with "allow-partial", once.
                const buffer = helper[5] as unknown[];
                const size = helper[2] as number;
                helper[1] = null;
                if (buffer.length > 0 && (kind === 8 || (size < 0 && buffer.length < -size))) return buffer;
            }
            return helper;
        }
        const value = result.value;
        if (kind === 3 || kind === 4) return value;
        if (kind === 8 || kind === 9) {
            const size = (helper[2] as number) < 0 ? -(helper[2] as number) : helper[2] as number;
            let buffer = helper[5] as unknown[];
            if (kind === 9 && buffer.length === size) { // A full window drops its oldest.
                const moved: unknown[] = [];
                for (let i = 1; i < size; i++) defineResult(moved, i - 1, buffer[i]);
                buffer = moved;
                helper[5] = buffer;
            }
            defineResult(buffer, buffer.length, value);
            if (buffer.length < size) continue;
            if (kind === 8) {
                helper[5] = [];
                return buffer;
            }
            const window: unknown[] = [];
            for (let i = 0; i < size; i++) defineResult(window, i, buffer[i]);
            return window;
        }
        const counter = helper[3] as number;
        helper[3] = counter + 1;
        let answer: unknown = undefined;
        try {
            answer = invokeCallback(undefined, helper[2], value, counter);
        } catch (error) {
            iterCloseThrow(iterated, error);
        }
        if (kind === 1) return answer;
        if (answer) return value;
    }
}

// The helper's return: the iterators it holds closed, flatMap's inner one first.
function iterHelperClose(helper: unknown[]): void {
    const kind = helper[0] as number;
    const inner = helper[4] as unknown[];
    if (kind === 6) {
        if (inner !== undefined) iterClose(inner);
        return;
    }
    const iterated = helper[1] as unknown[];
    if (kind === 5 && inner !== undefined) {
        try {
            iterClose(inner);
        } catch (error) {
            iterCloseThrow(iterated, error);
        }
    }
    if (iterated !== null) iterClose(iterated);
}

// %IteratorHelperPrototype%'s next, or return (closing true), of every helper but zip's.
export function iterHelperStep(helper: unknown, record: unknown, closing: unknown): unknown {
    const state = record as unknown[];
    try {
        if (closing === true) {
            iterHelperClose(state);
            return iterAnswer(helper, undefined, true);
        }
        const value = iterHelperNext(state);
        return value === state ? iterAnswer(helper, undefined, true) : iterAnswer(helper, value, false);
    } catch (error) {
        iter_helper_state(helper, 3);
        throw error;
    }
}

// Iterator.prototype's forEach (mode 0), some (1), every (2), find (3), reduce (4; given false
// without an initial value), toArray (5), includes (6) and join (7): an argument refused closes the
// receiver with its error, then each value of GetIteratorDirect's record in turn.
export function iterConsume(mode: unknown, self: unknown, first: unknown, second: unknown, given: unknown): unknown {
    if (!iterIsObject(self)) type_error("Iterator.prototype method called on a value that is not an object");
    let separator = ",";
    let skip = 0;
    try {
        if ((mode as number) <= 4) {
            if (typeof first !== "function") type_error("The callback is not a function");
        } else if (mode === 6 && second !== undefined) { // skippedElements is not converted.
            const finite = typeof second === "number" && second - second === 0;
            if (typeof second !== "number" || second !== second || (finite && second % 1 !== 0)) type_error("skippedElements must be an integral number");
            if ((second as number) < 0 || (finite && (second as number) > 9007199254740991)) arr_range_error("skippedElements must be an integer from 0 to 2^53 - 1");
            skip = second as number;
        } else if (mode === 7 && first !== undefined) separator = `${first}`;
    } catch (error) {
        iterCloseThrow([self, undefined], error);
    }
    const iterated: unknown[] = [self, (self as any).next];
    let counter = 0;
    let accumulator: unknown = second;
    if (mode === 4 && given !== true) {
        const result = iterStep(iterated) as any;
        if (result.done) type_error("Reduce of empty iterator with no initial value");
        accumulator = result.value;
        counter = 1;
    }
    const items: unknown[] = p6r_realm_array([]) as unknown[];
    let text = "";
    for (;;) {
        const result = iterStep(iterated) as any;
        if (result.done) break;
        const value = result.value;
        if (mode === 5) {
            defineResult(items, items.length, value);
            continue;
        }
        if (mode === 6) {
            if (skip > 0) {
                if (skip !== Infinity) skip--;
            } else if (value === first || (value !== value && first !== first)) { // SameValueZero
                iterClose(iterated);
                return true;
            }
            continue;
        }
        if (mode === 7) {
            let part = "";
            try {
                if (value !== undefined && value !== null) part = `${value}`;
            } catch (error) {
                iterCloseThrow(iterated, error);
            }
            text = counter === 0 ? part : text + separator + part;
            counter++;
            continue;
        }
        let answer: unknown = undefined;
        try {
            answer = mode === 4 ? invokeCallback(undefined, first, accumulator, value, counter) : invokeCallback(undefined, first, value, counter);
        } catch (error) {
            iterCloseThrow(iterated, error);
        }
        counter++;
        if (mode === 4) accumulator = answer;
        else if (mode === 1 && answer) {
            iterClose(iterated);
            return true;
        } else if (mode === 2 && !answer) {
            iterClose(iterated);
            return false;
        } else if (mode === 3 && answer) {
            iterClose(iterated);
            return value;
        }
    }
    if (mode === 1 || mode === 6) return false;
    if (mode === 2) return true;
    if (mode === 4) return accumulator;
    if (mode === 5) return items;
    if (mode === 7) return text;
    return undefined;
}

// Object.groupBy (property true) and Map.groupBy (GroupBy, 7.3.35): each value appended to its
// key's group in target, an object with a null prototype or a Map that no program sees yet.
export function iterGroupBy(items: unknown, callback: unknown, target: unknown, property: unknown): unknown {
    if (items === undefined || items === null) type_error("groupBy requires an iterable");
    if (typeof callback !== "function") type_error("The callback is not a function");
    const record = iterOpen(items);
    for (let k = 0; ; k++) {
        if (k >= 9007199254740991) iterCloseThrow(record, arrTypeError("groupBy: too many elements"));
        const result = iterStep(record) as any;
        if (result.done) return target;
        const value = result.value;
        let key: unknown = undefined;
        try {
            key = invokeCallback(undefined, callback, value, k);
            if (property === true) key = objToKey(key);
        } catch (error) {
            iterCloseThrow(record, error);
        }
        const group = coll_group(target, key) as unknown[];
        defineResult(group, group.length, value);
    }
}

// Math.sumPrecise(items) (21.3.2.34): the values, each a Number or the iterator is closed with a
// TypeError, summed exactly in C.
export function iterSum(items: unknown): unknown {
    if (items === undefined || items === null) type_error("Math.sumPrecise requires an iterable");
    const record = iterOpen(items);
    const values: unknown[] = [];
    for (;;) {
        const result = iterStep(record) as any;
        if (result.done) return math_sum_list(values);
        const value = result.value;
        if (typeof value !== "number") iterCloseThrow(record, arrTypeError("Math.sumPrecise: a value is not a number"));
        defineResult(values, values.length, value);
    }
}

// Object.fromEntries(iterable) (20.1.2.7): each entry's key and value defined on a new object.
export function iterFromEntries(iterable: unknown): unknown {
    if (iterable === undefined || iterable === null) type_error("Object.fromEntries: the value is not iterable");
    const made: any = {};
    const record = iterOpen(iterable);
    for (;;) {
        const result = iterStep(record) as any;
        if (result.done) return made;
        const entry = result.value;
        try {
            if (!iterIsObject(entry)) type_error("Iterator value is not an entry object");
            const key = (entry as any)[0];
            const value = (entry as any)[1];
            if (!objCreateDataProperty(made, objToKey(key), value)) type_error("Cannot define the property");
        } catch (error) {
            iterCloseThrow(record, error);
        }
    }
}

// An iterable's values as a list, given back to the native as an array: Intl.ListFormat's format and
// formatToParts (mode 0, StringListFromIterable: a value that is not a string closes the iterator),
// called on receiver, or new URLSearchParams(init) (mode 1), constructed with receiver as the new
// target.
export function iterCollect(iterable: unknown, mode: unknown, receiver: unknown, callee: unknown): unknown {
    const record = iterOpen(iterable);
    const list: unknown[] = [];
    for (;;) {
        const result = iterStep(record) as any;
        if (result.done) break;
        const value = result.value;
        if (mode === 0 && typeof value !== "string") iterCloseThrow(record, arrTypeError("Iterable yielded a value that is not a string"));
        defineResult(list, list.length, value);
    }
    if (mode === 0) return invokeCallback(receiver, callee, list);
    return invokeCallback(undefined, arr_native("Reflect.construct"), callee, [list], receiver);
}

// %IteratorPrototype%'s constructor (constructor true) and @@toStringTag setters on a Proxy
// (27.1.4.1.2, 27.1.4.14.2): SetterThatIgnoresPrototypeProperties, its traps called from this frame.
export function iterSetIgnoring(self: unknown, constructor: unknown, value: unknown): unknown {
    return objSetIgnoringPrototype(self, constructor === true ? "constructor" : Symbol.toStringTag, value);
}
