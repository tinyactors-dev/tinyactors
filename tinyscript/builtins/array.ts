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

// Array.from(items, mapfn, thisArg) (23.1.2.1), C its this value: an iterable's values, else an
// array-like's elements, each mapped when mapfn is given, defined in Construct(C) or a new array.
export function arrFrom(constructor: unknown, items: unknown, mapfn: unknown, thisArg: unknown): unknown {
    const mapping = mapfn !== undefined;
    if (mapping) requireCallable(mapfn);
    if (items === undefined || items === null) type_error("Array.from: the items are null or undefined");
    const method = (items as any)[arr_symbol(-4) as symbol];
    if (method !== undefined && method !== null) {
        const made = arr_is_constructor(constructor) ? new (constructor as any)() : [];
        requireCallable(method);
        const record = iterFromMethod(items, method);
        for (let k = 0; ; k++) {
            if (k >= 9007199254740991) iterCloseThrow(record, arrTypeError("Array.from: too many elements"));
            const result = iterStep(record) as any;
            if (result.done) {
                arrSetLength(made, k);
                return made;
            }
            let value = result.value;
            try {
                if (mapping) value = invokeCallback(thisArg, mapfn, value, k);
                arrDefine(made, k, value);
            } catch (error) {
                iterCloseThrow(record, error);
            }
        }
    }
    return arrFromLike(constructor, items, mapfn, thisArg);
}

// Array.from's array-like steps (23.1.2.1, from step 6), and Array.of's over its items' list:
// Construct(C, « len ») or ArrayCreate(len), each element defined, then Set(A, "length", len, true).
function arrFromLike(constructor: unknown, items: unknown, mapfn: unknown, thisArg: unknown): unknown {
    const like = items as any; // ToObject: a primitive's reads go through its wrapper.
    const length = arrToLength(like.length);
    const made = arr_is_constructor(constructor) ? new (constructor as any)(length) : arrCreate(length);
    for (let k = 0; k < length; k++) {
        let value = like[k];
        if (mapfn !== undefined) value = invokeCallback(thisArg, mapfn, value, k);
        arrDefine(made, k, value);
    }
    arrSetLength(made, length);
    return made;
}

// Array.of(...items) (23.1.2.3) with a this other than %Array%: items is the arguments' list.
export function arrOf(constructor: unknown, items: unknown): unknown {
    return arrFromLike(constructor, items, undefined, undefined);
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

// ToIntegerOrInfinity(value).
function arrInteger(value: unknown): number {
    const number = +(value as number);
    if (number !== number) return 0;
    if (number === 1 / 0 || number === -1 / 0) return number;
    return number - (number % 1) + 0;
}

// A relative index clamped to [0, length] (the start and end arguments of 23.1.3).
function arrClamp(relative: number, length: number): number {
    if (relative < 0) return relative + length > 0 ? relative + length : 0;
    return relative < length ? relative : length;
}

// ArrayCreate(length)'s RangeError, then the array, empty (its elements are defined after).
function arrCreate(length: number): any {
    if (length > 4294967295) arr_range_error("Invalid array length");
    return p6r_realm_array([]);
}

// Set(O, "length", length, true): a Proxy's through Reflect.set, whose false is a TypeError.
function arrSetLength(object: any, length: number): void {
    if (arr_kind(object) !== 23) { // TA_PROXY (src/internal.h)
        object.length = length;
        return;
    }
    if (!invokeCallback(undefined, arr_native("Reflect.set"), object, "length", length)) type_error("Cannot assign to read only property 'length'");
}

// The move of one element (copyWithin, unshift, shift): Set when from is present, else delete to.
function arrMove(object: any, from: number, to: number): void {
    if (from in object) object[to] = object[from];
    else delete object[to];
}

// The SameValueZero of includes.
function arrSameValueZero(left: unknown, right: unknown): boolean {
    return left === right || (left !== left && right !== right);
}

// A call's argument from its list, undefined past the count (the list's chain is never read).
function arrArg(list: unknown[], index: number): unknown {
    return index < list.length ? list[index] : undefined;
}

// Array.prototype's element methods over a receiver whose steps run guest code (a Proxy, a getter, an
// element's ToString of the program's), each in its specification's order. mode: 0 reverse,
// 1 toReversed, 2 with, 3 toSpliced, 4 copyWithin, 5 fill, 6 unshift, 7 shift, 8 push, 9 includes,
// 10 indexOf, 11 lastIndexOf, 12 join, 14 toString, 15 at, 16 pop; args holds the call's arguments.
export function arrElements(method: unknown, receiver: unknown, args: unknown): unknown {
    const mode = method as number;
    const object = receiver as any;
    const list = args as unknown[];
    const count = list.length;
    if (mode === 14) {
        const join = object.join;
        return invokeCallback(object, typeof join === "function" ? join : arr_native("Object.prototype.toString"));
    }
    const length = arrToLength(object.length);
    if (mode === 15) { // at
        const relative = arrInteger(arrArg(list, 0));
        const actual = relative >= 0 ? relative : length + relative;
        return actual >= length || actual < 0 ? undefined : object[actual];
    }
    if (mode === 0) {
        const middle = (length - (length % 2)) / 2;
        for (let lower = 0; lower !== middle; lower++) {
            const upper = length - lower - 1;
            const lowerExists = lower in object;
            const lowerValue = lowerExists ? object[lower] : undefined;
            const upperExists = upper in object;
            const upperValue = upperExists ? object[upper] : undefined;
            if (lowerExists && upperExists) {
                object[lower] = upperValue;
                object[upper] = lowerValue;
            } else if (upperExists) {
                object[lower] = upperValue;
                delete object[upper];
            } else if (lowerExists) {
                delete object[lower];
                object[upper] = lowerValue;
            }
        }
        return object;
    }
    if (mode === 1) {
        const made = arrCreate(length);
        for (let k = 0; k < length; k++) arrDefine(made, k, object[length - k - 1]);
        return made;
    }
    if (mode === 2) {
        const relative = arrInteger(arrArg(list, 0));
        const actual = relative >= 0 ? relative : length + relative;
        if (actual >= length || actual < 0) arr_range_error("Invalid index");
        const made = arrCreate(length);
        for (let k = 0; k < length; k++) arrDefine(made, k, k === actual ? arrArg(list, 1) : object[k]);
        return made;
    }
    if (mode === 3) {
        const start = arrClamp(arrInteger(arrArg(list, 0)), length);
        const inserted = count > 2 ? count - 2 : 0;
        let skipped = 0;
        if (count === 1) skipped = length - start;
        else if (count > 1) {
            const wanted = arrInteger(arrArg(list, 1));
            skipped = wanted < 0 ? 0 : wanted > length - start ? length - start : wanted;
        }
        const newLength = length + inserted - skipped;
        if (newLength > 9007199254740991) type_error("Invalid array length");
        const made = arrCreate(newLength);
        let i = 0;
        for (; i < start; i++) arrDefine(made, i, object[i]);
        for (let j = 2; j < count; j++) arrDefine(made, i++, list[j]);
        for (let r = start + skipped; i < newLength; i++, r++) arrDefine(made, i, object[r]);
        return made;
    }
    if (mode === 4) {
        let to = arrClamp(arrInteger(arrArg(list, 0)), length);
        let from = arrClamp(arrInteger(arrArg(list, 1)), length);
        const end = arrArg(list, 2) === undefined ? length : arrClamp(arrInteger(arrArg(list, 2)), length);
        let moves = end - from < length - to ? end - from : length - to;
        let direction = 1;
        if (from < to && to < from + moves) {
            direction = -1;
            from += moves - 1;
            to += moves - 1;
        }
        for (; moves > 0; moves--, from += direction, to += direction) arrMove(object, from, to);
        return object;
    }
    if (mode === 5) {
        const end = arrArg(list, 2) === undefined ? length : arrClamp(arrInteger(arrArg(list, 2)), length);
        for (let k = arrClamp(arrInteger(arrArg(list, 1)), length); k < end; k++) object[k] = arrArg(list, 0);
        return object;
    }
    if (mode === 6) {
        if (count > 0) {
            if (length + count > 9007199254740991) type_error("Pushing too many elements");
            for (let k = length; k > 0; k--) arrMove(object, k - 1, k + count - 1);
            for (let j = 0; j < count; j++) object[j] = list[j];
        }
        arrSetLength(object, length + count);
        return length + count;
    }
    if (mode === 7) {
        if (length === 0) {
            arrSetLength(object, 0);
            return undefined;
        }
        const first = object[0];
        for (let k = 1; k < length; k++) arrMove(object, k, k - 1);
        delete object[length - 1];
        arrSetLength(object, length - 1);
        return first;
    }
    if (mode === 16) { // pop
        if (length === 0) {
            arrSetLength(object, 0);
            return undefined;
        }
        const last = object[length - 1];
        delete object[length - 1];
        arrSetLength(object, length - 1);
        return last;
    }
    if (mode === 8) {
        if (length + count > 9007199254740991) type_error("Pushing too many elements");
        for (let j = 0; j < count; j++) object[length + j] = list[j];
        arrSetLength(object, length + count);
        return length + count;
    }
    if (mode === 12) {
        const separator = arrArg(list, 0) === undefined ? "," : `${arrArg(list, 0)}`;
        let text = "";
        for (let k = 0; k < length; k++) {
            if (k > 0) text += separator;
            const element = object[k];
            if (element !== undefined && element !== null && !arr_joining(element)) text += `${element}`;
        }
        return text;
    }
    // includes, indexOf, lastIndexOf.
    if (length === 0) return mode === 9 ? false : -1;
    if (mode === 11) {
        const n = count >= 2 ? arrInteger(arrArg(list, 1)) : length - 1;
        if (n === -1 / 0) return -1;
        for (let k = n >= 0 ? (n < length - 1 ? n : length - 1) : length + n; k >= 0; k--)
            if (k in object && object[k] === arrArg(list, 0)) return k;
        return -1;
    }
    const n = arrInteger(arrArg(list, 1));
    if (n === 1 / 0) return mode === 9 ? false : -1;
    for (let k = n >= 0 ? n : length + n > 0 ? length + n : 0; k < length; k++) {
        if (mode === 9) {
            if (arrSameValueZero(object[k], arrArg(list, 0))) return true;
        } else if (k in object && object[k] === arrArg(list, 0)) return k;
    }
    return mode === 9 ? false : -1;
}

// CanonicalizeLocaleList over a Proxy locales argument (Intl's constructors and methods): its
// elements, each a string or an object, copied into an array the native then takes with options.
// construct is true for a construction, whose new target is receiver.
export function arrLocales(callee: unknown, receiver: unknown, construct: unknown, locales: unknown, options: unknown): unknown {
    const object = locales as any;
    const length = arrToLength(object.length);
    const list: unknown[] = [];
    for (let k = 0; k < length; k++) {
        if (!(k in object)) continue;
        const tag = object[k];
        if (typeof tag !== "string" && !iterIsObject(tag)) type_error("Language ID should be string or object");
        defineResult(list, list.length, tag);
    }
    if (construct === true) return invokeCallback(undefined, arr_native("Reflect.construct"), callee, [list, options], receiver);
    return invokeCallback(receiver, callee, list, options);
}

// IsArray(value): an array, or a Proxy whose target is one (its revoked handler throws).
function arrIsArray(value: unknown): boolean {
    const kind = arr_kind(value);
    if (kind === 23) return invokeCallback(undefined, arr_native("Array.isArray"), value) as boolean; // TA_PROXY
    return kind === 7; // TA_ARRAY (src/internal.h)
}

// ArrayCreate(length), length's holes in it.
function arrSpeciesDefault(length: number): any {
    const made = arrCreate(length);
    if (length > 0) arrSetLength(made, length);
    return made;
}

// ArraySpeciesCreate(original, length) (10.4.2.3).
function arrSpeciesCreate(original: any, length: number): any {
    if (!arrIsArray(original)) return arrSpeciesDefault(length);
    let constructor = original.constructor;
    if (arr_other_realm_array(constructor)) constructor = undefined;
    if (iterIsObject(constructor)) {
        constructor = constructor[arr_symbol(-9) as symbol];
        if (constructor === null) constructor = undefined;
    }
    if (constructor === undefined) return arrSpeciesDefault(length);
    if (!arr_is_constructor(constructor)) type_error("Array species constructor is not a constructor");
    return new (constructor as any)(length);
}

// The elements of source from first to last copied into target from at, holes skipped: the
// next index of target.
function arrCopyInto(target: any, source: any, first: number, last: number, at: number): number {
    for (let k = first; k < last; k++, at++)
        if (k in source) arrDefine(target, at, source[k]);
    return at;
}

// FlattenIntoArray(target, source, sourceLen, start, depth, mapper, thisArg) (23.1.3.13.1): with
// mapper (flatMap's, depth 1), each element is mapper's answer.
function arrFlatten(target: any, source: any, length: number, start: number, depth: number, mapper: unknown, thisArg: unknown): number {
    let at = start;
    for (let k = 0; k < length; k++) {
        if (!(k in source)) continue;
        let element = source[k];
        if (mapper !== undefined) element = invokeCallback(thisArg, mapper, element, k, source);
        if (depth > 0 && arrIsArray(element)) {
            at = arrFlatten(target, element, arrToLength(element.length), at, depth === 1 / 0 ? depth : depth - 1, undefined, undefined);
            continue;
        }
        if (at >= 9007199254740991) type_error("Array-like length exceeds safe integer");
        arrDefine(target, at, element);
        at++;
    }
    return at;
}

// Array.prototype.slice, splice, concat and flat over a receiver whose steps run guest code (a
// Proxy, a getter, a species of the program's), each in its specification's order. mode: 0 slice,
// 1 splice, 2 concat, 3 flat; args holds the call's arguments.
export function arrSpecies(method: unknown, receiver: unknown, args: unknown): unknown {
    const mode = method as number;
    const object = receiver as any;
    const list = args as unknown[];
    const count = list.length;
    if (mode === 2) {
        const made = arrSpeciesCreate(object, 0);
        let n = 0;
        for (let i = -1; i < count; i++) {
            const item = i < 0 ? object : (list[i] as any);
            let spread = false;
            if (iterIsObject(item)) {
                const flag = item[arr_symbol(-3) as symbol];
                spread = flag !== undefined ? !!flag : arrIsArray(item);
            }
            if (spread) {
                const length = arrToLength(item.length);
                if (n + length > 9007199254740991) type_error("Concatenated length exceeds the safe integer range");
                n = arrCopyInto(made, item, 0, length, n);
            } else {
                if (n >= 9007199254740991) type_error("Concatenated length exceeds the safe integer range");
                arrDefine(made, n, item);
                n++;
            }
        }
        arrSetLength(made, n);
        return made;
    }
    const length = arrToLength(object.length);
    if (mode === 3) {
        let depth = 1;
        if (arrArg(list, 0) !== undefined) {
            depth = arrInteger(arrArg(list, 0));
            if (depth < 0) depth = 0;
        }
        const made = arrSpeciesCreate(object, 0);
        arrFlatten(made, object, length, 0, depth, undefined, undefined);
        return made;
    }
    const start = arrClamp(arrInteger(arrArg(list, 0)), length);
    if (mode === 0) {
        const end = arrArg(list, 1) === undefined ? length : arrClamp(arrInteger(arrArg(list, 1)), length);
        const made = arrSpeciesCreate(object, end > start ? end - start : 0);
        arrSetLength(made, arrCopyInto(made, object, start, end, 0));
        return made;
    }
    const items = count > 2 ? count - 2 : 0;
    let removed = 0;
    if (count === 1) removed = length - start;
    else if (count > 1) {
        const wanted = arrInteger(arrArg(list, 1));
        removed = wanted < 0 ? 0 : wanted > length - start ? length - start : wanted;
    }
    if (length + items - removed > 9007199254740991) type_error("Array-like length exceeds safe integer");
    const made = arrSpeciesCreate(object, removed);
    arrCopyInto(made, object, start, start + removed, 0);
    arrSetLength(made, removed);
    if (items < removed) {
        for (let k = start; k < length - removed; k++) arrMove(object, k + removed, k + items);
        for (let k = length; k > length - removed + items; k--) delete object[k - 1];
    } else if (items > removed) {
        for (let k = length - removed; k > start; k--) arrMove(object, k + removed - 1, k + items - 1);
    }
    for (let i = 0; i < items; i++) object[start + i] = list[i + 2];
    arrSetLength(object, length - removed + items);
    return made;
}

// Array.prototype's callback methods (mode: 1 forEach, 2 map, 3 filter, 4 some, 5 every, 6 find,
// 7 findLast, 8 findIndex, 9 findLastIndex, 10 reduce, 11 reduceRight, 16 flatMap) for what the C
// loop leaves (src/visit.c): from the start (resume undefined) for a receiver whose length or
// elements C does not read, a species of the program's or flatMap; else from where the C loop
// stopped, resume being [len, k, A or the accumulator, whether a reduce has its accumulator].
export function arrVisit(method: unknown, receiver: unknown, callback: unknown, option: unknown, provided: unknown, resume: unknown): unknown {
    const mode = method as number;
    const object = receiver as any;
    const fresh = resume === undefined;
    const state = (fresh ? [] : resume) as unknown[];
    const length = fresh ? arrToLength(object.length) : state[0] as number;
    if (fresh) requireCallable(callback);
    if (mode === 16) {
        const made = arrSpeciesCreate(object, 0);
        arrFlatten(made, object, length, 0, 1, callback, option);
        return made;
    }
    if (mode === 10 || mode === 11) {
        const step = mode === 10 ? 1 : -1;
        let k = fresh ? (mode === 10 ? 0 : length - 1) : state[1] as number;
        let accumulator = fresh ? option : state[2];
        if (!(fresh ? provided === true : state[3] === true)) {
            let found = false;
            for (; !found && k >= 0 && k < length; k += step) {
                if (k in object) {
                    accumulator = object[k];
                    found = true;
                }
            }
            if (!found) type_error("Reduce of empty array with no initial value");
        }
        for (; k >= 0 && k < length; k += step)
            if (k in object) accumulator = invokeCallback(undefined, callback, accumulator, object[k], k, object);
        return accumulator;
    }
    if (mode >= 6 && mode <= 9) {
        const backward = mode === 7 || mode === 9;
        for (let k = fresh ? (backward ? length - 1 : 0) : state[1] as number; backward ? k >= 0 : k < length; k += backward ? -1 : 1) {
            const value = object[k];
            if (invokeCallback(option, callback, value, k, object)) return mode <= 7 ? value : k;
        }
        return mode <= 7 ? undefined : -1;
    }
    let made: any = undefined;
    if (fresh) made = mode === 2 ? arrSpeciesCreate(object, length) : mode === 3 ? arrSpeciesCreate(object, 0) : undefined;
    else made = state[2];
    let to = fresh || mode !== 3 ? 0 : made.length as number;
    for (let k = fresh ? 0 : state[1] as number; k < length; k++) {
        if (!(k in object)) continue;
        const value = object[k];
        const answer = invokeCallback(option, callback, value, k, object);
        if (mode === 2) arrDefine(made, k, answer);
        else if (mode === 3) {
            if (answer) arrDefine(made, to++, value);
        } else if (mode === 4) {
            if (answer) return true;
        } else if (mode === 5) {
            if (!answer) return false;
        }
    }
    if (mode === 4) return false;
    if (mode === 5) return true;
    if (mode === 2 && !fresh && made.length < length) made.length = length; // ArraySpeciesCreate(O, len)'s length; its holes stay.
    return made;
}

// SortCompare(x, y) (23.1.3.30.2) of two values neither undefined: comparefn's answer as a number,
// NaN +0; without one, x and y are [string, value] pairs, each value keyed by its string once, and
// their strings' code units order them.
function arrSortCompare(compare: unknown, x: unknown, y: unknown): number {
    if (compare !== undefined) {
        const answer = +(invokeCallback(undefined, compare, x, y) as number);
        return answer !== answer ? 0 : answer;
    }
    const left = (x as unknown[])[0] as string;
    const right = (y as unknown[])[0] as string;
    return left < right ? -1 : right < left ? 1 : 0;
}

// The values sorted, stable: a bottom-up merge, each run merged into a list defined afresh.
function arrMergeSort(values: unknown[], compare: unknown): unknown[] {
    let from = values;
    const count = values.length;
    for (let width = 1; width < count; width *= 2) {
        const into: unknown[] = [];
        let at = 0;
        for (let start = 0; start < count; start += 2 * width) {
            const middle = start + width < count ? start + width : count;
            const end = start + 2 * width < count ? start + 2 * width : count;
            let left = start;
            let right = middle;
            while (left < middle && right < end) {
                if (arrSortCompare(compare, from[right], from[left]) < 0) defineResult(into, at++, from[right++]);
                else defineResult(into, at++, from[left++]);
            }
            while (left < middle) defineResult(into, at++, from[left++]);
            while (right < end) defineResult(into, at++, from[right++]);
        }
        from = into;
    }
    return from;
}

// %TypedArray%.prototype.sort and toSorted with a comparator, and Array.prototype.sort and toSorted
// with a comparator or over a receiver whose reads, writes or ToString run guest code (23.1.3.30,
// 23.1.3.34, 23.2.3.29, 23.2.3.33). mode: 1 typed sort, 2 typed toSorted, 3 sort, 4 toSorted. A
// typed receiver comes validated with its length, toSorted's result made.
export function arrSort(method: unknown, receiver: unknown, compare: unknown, size: unknown, result: unknown): unknown {
    const mode = method as number;
    const object = receiver as any;
    const typed = mode <= 2;
    let length = size as number;
    if (!typed) {
        length = arrToLength(object.length);
        if (mode === 4 && length > 4294967295) arr_range_error("Invalid array length");
    }
    // SortIndexedProperties: sort skips holes; undefined sorts last, uncompared.
    const values: unknown[] = [];
    let undefineds = 0;
    for (let k = 0; k < length; k++) {
        if (mode === 3 && !(k in object)) continue;
        const value = object[k];
        if (value === undefined && !typed) undefineds++;
        else defineResult(values, values.length, value);
    }
    let sorted: unknown[];
    if (compare !== undefined) sorted = arrMergeSort(values, compare);
    else {
        const keyed: unknown[] = [];
        for (let i = 0; i < values.length; i++) defineResult(keyed, i, [`${values[i]}`, values[i]]);
        const ordered = arrMergeSort(keyed, undefined);
        sorted = [];
        for (let i = 0; i < ordered.length; i++) defineResult(sorted, i, (ordered[i] as unknown[])[1]);
    }
    if (typed) {
        const target = mode === 2 ? (result as any) : object;
        for (let j = 0; j < sorted.length; j++) target[j] = sorted[j];
        return target;
    }
    if (mode === 4) {
        const made = arrCreate(length);
        let j = 0;
        for (; j < sorted.length; j++) arrDefine(made, j, sorted[j]);
        for (; j < length; j++) arrDefine(made, j, undefined);
        return made;
    }
    let j = 0;
    for (; j < sorted.length; j++) object[j] = sorted[j];
    for (; j < sorted.length + undefineds; j++) object[j] = undefined;
    for (; j < length; j++) {
        if (arr_kind(object) === 23) {
            if (!invokeCallback(undefined, arr_native("Reflect.deleteProperty"), object, j)) type_error("Cannot delete property");
        } else delete object[j];
    }
    return object;
}

// The natives whose arguments convert in guest code (ToPrimitive of an object can call a guest
// valueOf, a Symbol's ToString throws), and the Array, %TypedArray% and RegExp members that call
// back: mode names the member (spec/tinyscript.xml's array-visitors, in order; ta_visitor_modes),
// and list, callback and option are ta_visitor_route's (src/builtin-array.c).
export function arrWide(mode: unknown, list: unknown, callback: unknown, option: unknown): unknown {
    const m = mode as number;
    // The String members (modes 18 to 57) share RequireObjectCoercible(this).
    if (m >= 18 && m <= 57 && (list === null || list === undefined)) type_error("String.prototype method called on null or undefined");
    if (m <= 17) return arrWideList(m, list as any, callback as any, option as any);
    if (m <= 43) return arrWideText(m, list as any, callback as any, option as any);
    if (m <= 49) return arrWideProtocol(m, list as any, callback as any, option as any);
    return arrWideConvert(m, list as any, callback as any, option as any);
}

// ToNumber(value) of an argument that may be undefined: undefined stays.
function arrWideOptional(value: any): any {
    return value === undefined ? undefined : +value;
}

// IsRegExp(value) of includes', startsWith' and endsWith's search string: a TypeError.
function arrWideNoRegExp(value: any): void {
    if (rxIsRegExp(value)) type_error("The search string must not be a regular expression");
}

// replaceAll's and matchAll's IsRegExp(value): its flags hold "g".
function arrWideGlobal(value: any): void {
    if (!rxIsRegExp(value)) return;
    const flags = value.flags;
    if (flags === null || flags === undefined || !`${flags}`.includes("g")) type_error("A global RegExp is required");
}

// A member of the value's (Symbol.replace, ...), called with the given arguments; undefined when
// the value is null or undefined or has none.
function arrWideDelegate(value: any, key: unknown, text: any, argument: any, pass: boolean): any {
    if (value === null || value === undefined) return undefined;
    const method = value[key as symbol];
    if (method === undefined || method === null) return undefined;
    requireCallable(method);
    return [pass ? invokeCallback(value, method, text, argument) : invokeCallback(value, method, text)];
}

// Each item converted with ToNumber, in order, then the native over the numbers.
function arrWideNumbers(native: unknown, list: any): unknown {
    const numbers: any = [];
    for (let i = 0; i < list.length; i++) numbers[i] = +list[i];
    return invokeCallback(undefined, arr_native("Reflect.apply"), native, undefined, numbers);
}

// flatMap, toLocaleString, %TypedArray%.prototype.toLocaleString, Math.max, min and hypot, and the
// String members that read one position.
function arrWideList(m: number, list: any, callback: any, option: any): unknown {
    if (m === 12) { // flatMap
        const length = arrToLength(list.length);
        requireCallable(callback);
        const result = arrSpeciesCreate(list, 0);
        arrFlatten(result, list, length, 0, 1, callback, option);
        return result;
    }
    if (m === 13 || m === 14) { // toLocaleString: locales and options, the typed array's length read once.
        const length = m === 13 ? arrToLength(list.length) : option as number;
        const locales = m === 13 ? callback : callback[0], options = m === 13 ? option : callback[1];
        let text = "";
        for (let at = 0; at < length; at++) {
            if (at > 0) text += ",";
            const item = list[at];
            if (item !== undefined && item !== null) text += `${invokeCallback(item, item.toLocaleString, locales, options)}`;
        }
        return text;
    }
    if (m === 15) return arrWideNumbers(arr_native("Math.max"), list);
    if (m === 16) return arrWideNumbers(arr_native("Math.min"), list);
    return arrWideNumbers(arr_native("Math.hypot"), list);
}

// The String members whose receiver and arguments convert with ToString or ToNumber.
function arrWideText(m: number, list: any, callback: any, option: any): unknown {
    if (m === 26 || m === 27 || m === 28) { // includes, startsWith, endsWith
        const text = `${list}`;
        arrWideNoRegExp(callback);
        const search = `${callback}`, position = arrWideOptional(option);
        if (m === 26) return text.includes(search, position);
        return m === 27 ? text.startsWith(search, position) : text.endsWith(search, position);
    }
    if (m === 35 || m === 36) { // padStart, padEnd
        const text = `${list}`, width = +callback;
        if (!(width >= text.length + 1)) return text;
        if (typeof option === "symbol") type_error("Cannot convert a Symbol to a string");
        const filler = option === undefined ? undefined : `${option}`;
        return m === 35 ? text.padStart(width, filler) : text.padEnd(width, filler);
    }
    if (m === 39 || m === 40) { // toLocaleLowerCase, toLocaleUpperCase
        const text = `${list}`;
        return invokeCallback(text, m === 39 ? text.toLocaleLowerCase : text.toLocaleUpperCase, callback);
    }
    if (m === 41) { // localeCompare(that, locales, options): the last two as one array.
        const text = `${list}`;
        return invokeCallback(text, text.localeCompare, `${callback}`, option[0], option[1]);
    }
    if (m === 43) { // concat: the arguments as one array.
        let out = `${list}`;
        for (let i = 0; i < callback.length; i++) out += `${callback[i]}`;
        return out;
    }
    const text = `${list}`;
    if (m === 18) return text.charCodeAt(+callback);
    if (m === 19) return text.charAt(+callback);
    if (m === 20) return text.at(+callback);
    if (m === 21) return text.codePointAt(+callback);
    if (m === 22) return text.slice(+callback, arrWideOptional(option));
    if (m === 23) return text.substring(+callback, arrWideOptional(option));
    if (m === 24) return text.indexOf(`${callback}`, +option);
    if (m === 25) return text.lastIndexOf(`${callback}`, +option);
    if (m === 29) return text.trim();
    if (m === 30) return text.trimStart();
    if (m === 31) return text.trimEnd();
    if (m === 32) return text.isWellFormed();
    if (m === 33) return text.toWellFormed();
    if (m === 34) return text.repeat(+callback);
    if (m === 37) return text.toLowerCase();
    if (m === 38) return text.toUpperCase();
    return text.normalize(callback === undefined ? undefined : `${callback}`); // 42
}

// replace, replaceAll, match, matchAll, search and split: the argument's own protocol method when
// it has one, else the string's.
function arrWideProtocol(m: number, list: any, callback: any, option: any): unknown {
    if (m === 45 || m === 47) arrWideGlobal(callback);
    const key = m <= 45 ? Symbol.replace : m === 46 ? Symbol.match : m === 47 ? Symbol.matchAll : m === 48 ? Symbol.search : Symbol.split;
    const delegated = arrWideDelegate(callback, key, list, option, m <= 45 || m === 49);
    if (delegated !== undefined) return delegated[0];
    const text = `${list}`;
    if (m >= 46 && m <= 48) {
        const made = invokeCallback(undefined, arr_native("Reflect.construct"), arr_native("RegExp"), m === 47 ? [callback, "g"] : [callback]) as any;
        return invokeCallback(made, made[key], text);
    }
    if (m === 49) {
        const limit = arrWideOptional(option);
        return text.split(callback === undefined ? undefined : `${callback}`, limit);
    }
    const search = `${callback}`;
    if (typeof option !== "function") return m === 44 ? text.replace(search, `${option}`) : text.replaceAll(search, `${option}`);
    if (m === 44) {
        const found = text.indexOf(search);
        if (found < 0) return text;
        return text.slice(0, found) + `${invokeCallback(undefined, option, search, found, text)}` + text.slice(found + search.length);
    }
    const width = search.length;
    let replaced = "";
    let end = 0;
    let found = text.indexOf(search);
    while (found >= 0) {
        replaced += text.slice(end, found) + `${invokeCallback(undefined, option, search, found, text)}`;
        end = found + width;
        const next = found + (width > 0 ? width : 1);
        found = next <= text.length ? text.indexOf(search, next) : -1;
    }
    return replaced + text.slice(end);
}

// Number(value) (ToPrimitive with hint number, 7.1.1).
function arrWideNumber(list: any): unknown {
    let value = list;
    const exotic = list[Symbol.toPrimitive];
    if (exotic !== undefined && exotic !== null) {
        requireCallable(exotic);
        value = invokeCallback(list, exotic, "number");
        if ((typeof value === "object" && value !== null) || typeof value === "function") type_error("Cannot convert object to primitive value");
        return invokeCallback(undefined, arr_native("Number"), value);
    }
    const valueOf = list.valueOf;
    if (typeof valueOf === "function") {
        const result = invokeCallback(list, valueOf);
        if ((typeof result !== "object" || result === null) && typeof result !== "function") return invokeCallback(undefined, arr_native("Number"), result);
    }
    const toString = list.toString;
    if (typeof toString === "function") {
        const result = invokeCallback(list, toString);
        if ((typeof result !== "object" || result === null) && typeof result !== "function") return invokeCallback(undefined, arr_native("Number"), result);
    }
    return type_error("Cannot convert object to primitive value");
}

// String(value), Number(value), Number.prototype's toFixed, toPrecision and toExponential,
// String.fromCharCode, fromCodePoint and raw, RegExp.prototype's @@match and @@replace, and
// Array.prototype's indexOf and lastIndexOf.
function arrWideConvert(m: number, list: any, callback: any, option: any): unknown {
    if (m === 50) return `${list}`;
    if (m === 51) return arrWideNumber(list);
    if (m === 52) { const digits = +callback; return (+list).toFixed(digits); }
    if (m === 53) { const digits = +callback; return (+list).toPrecision(digits); }
    if (m === 54) { const digits = +callback; return (+list).toExponential(digits); }
    if (m === 55 || m === 56) {
        const native = arr_native(m === 55 ? "String.fromCharCode" : "String.fromCodePoint");
        let out = "";
        for (let i = 0; i < list.length; i++) out += invokeCallback(undefined, native, +list[i]);
        return out;
    }
    if (m === 57) { // raw: the template, and the substitutions as one array.
        const raw = list.raw;
        if (raw === null || raw === undefined) type_error("String.raw: the template has no raw strings");
        const count = arrToLength(raw.length);
        let out = "";
        for (let i = 0; i < count; i++) {
            out += `${raw[i]}`;
            if (i + 1 < count && i < callback.length) out += `${callback[i]}`;
        }
        return out;
    }
    if (m === 58) return rxMatch(list, callback);
    if (m === 59) return rxReplace(list, callback, option);
    // indexOf (60) and lastIndexOf (61): fromIndex as the rest of the arguments.
    const length = arrToLength(list.length);
    if (length === 0) return -1;
    let k = option.length > 0 ? +option[0] : m === 60 ? 0 : length - 1;
    k = k !== k ? 0 : (k === 1 / 0 || k === -1 / 0 ? k : k - k % 1);
    if (m === 60) {
        if (k >= length) return -1;
        if (k < 0) { k = length + k; if (k < 0) k = 0; }
        for (; k < length; k++) if (k in list && list[k] === callback) return k;
        return -1;
    }
    if (k === -1 / 0) return -1;
    if (k >= 0) { if (k > length - 1) k = length - 1; } else k = length + k;
    for (; k >= 0; k--) if (k in list && list[k] === callback) return k;
    return -1;
}
