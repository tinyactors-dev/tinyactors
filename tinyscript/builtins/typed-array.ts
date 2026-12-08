// %TypedArray% built-ins in bytecode (ECMA-262 23.2) for what the C paths leave: a source that is a
// Proxy or whose elements run getters or conversions of the program's, a species of the program's,
// a comparator. An entry point takes every parameter as unknown: C passes tagged values.

// The rest of a typed array's fill from an array-like (InitializeTypedArrayFromArrayLike,
// SetTypedArrayFromArrayLike) once the native fill meets an element whose Get or conversion can be
// guest code: from index to length, each element read and stored at offset + k, whose ToNumber or
// ToBigInt may call valueOf. A length below 0 is not read yet (set from a Proxy): it is
// LengthOfArrayLike(source), checked against limit, the target's length before the read. The
// answer is the new typed array for a constructor, undefined for set.
export function taFill(source: unknown, target: unknown, index: unknown, length: unknown, offset: unknown, answer: unknown,
    limit: unknown): unknown {
    const from = source as any;
    const into = target as any;
    const at = offset as number;
    let count = length as number;
    if (count < 0) {
        count = arrToLength(from.length);
        if (count + at > (limit as number)) arr_range_error("offset is out of bounds");
    }
    for (let k = index as number; k < count; k++) into[at + k] = from[k];
    return answer;
}

// %TypedArray%.prototype.subarray (23.2.3.30), ArrayBuffer.prototype.slice (25.1.6.7) and
// SharedArrayBuffer.prototype.slice (25.2.5.6) when a start or end is an object or the species is
// the program's. mode: 4 subarray, 5 ArrayBuffer, 6 SharedArrayBuffer. length is the receiver's
// before the conversions; a subarray's tracking, byte offset, element size and buffer come with it.
export function taView(method: unknown, receiver: unknown, args: unknown, length: unknown, tracking: unknown, offset: unknown,
    size: unknown, buffer: unknown): unknown {
    const mode = method as number;
    const list = args as unknown[];
    const total = length as number;
    const start = arrClamp(arrInteger(arrArg(list, 0)), total);
    const omitted = arrArg(list, 1) === undefined;
    const end = omitted ? total : arrClamp(arrInteger(arrArg(list, 1)), total);
    const count = end > start ? end - start : 0;
    // SpeciesConstructor(O, defaultConstructor) (7.3.22).
    let constructor = (receiver as any).constructor;
    if (constructor === undefined) constructor = ta_view_default(receiver, mode);
    else {
        if (!iterIsObject(constructor)) type_error("object.constructor is not an object");
        constructor = constructor[arr_symbol(-9) as symbol];
        if (constructor === undefined || constructor === null) constructor = ta_view_default(receiver, mode);
        else if (!arr_is_constructor(constructor)) type_error("object.constructor[Symbol.species] is not a constructor");
    }
    if (mode === 4) {
        const begin = (offset as number) + start * (size as number);
        const made = tracking === true && omitted ? new (constructor as any)(buffer, begin) : new (constructor as any)(buffer, begin, count);
        return ta_view_check(receiver, made, mode);
    }
    const made = new (constructor as any)(count);
    ta_view_check(receiver, made, mode);
    return ta_view_copy(receiver, made, start, count);
}

// new %TypedArray%(object) for an object whose values come from its iterator (23.2.5.1, with
// InitializeTypedArrayFromList) or its elements: the values listed, then a typed array of type with
// prototype (undefined: the constructor's own), each Set converting its value.
export function taConstruct(source: unknown, prototype: unknown, type: unknown): unknown {
    const method = (source as any)[arr_symbol(-4) as symbol];
    let values: any = source;
    let length = 0;
    if (method !== undefined && method !== null) {
        requireCallable(method);
        const record = iterFromMethod(source, method);
        const list: unknown[] = [];
        for (;;) {
            const result = iterStep(record) as any;
            if (result.done) break;
            defineResult(list, list.length, result.value);
        }
        values = list;
        length = list.length;
    } else length = arrToLength(values.length);
    const made = ta_typed_create(length, type, prototype) as any;
    for (let k = 0; k < length; k++) made[k] = values[k];
    return made;
}

// TypedArrayCreateFromConstructor(C, « length ») (23.2.4.2).
function taCreateFrom(constructor: unknown, length: number): any {
    return ta_typed_check(new (constructor as any)(length), undefined, length);
}

// %TypedArray%.from(source, mapfn, thisArg) (23.2.2.1), C its this value (a constructor, the native
// checked): an iterable's values listed first, else an array-like's elements, each mapped when
// mapfn is given and Set on the typed array C made.
export function taFrom(constructor: unknown, source: unknown, mapfn: unknown, thisArg: unknown): unknown {
    const mapping = mapfn !== undefined;
    if (mapping) requireCallable(mapfn);
    const method = (source as any)[arr_symbol(-4) as symbol];
    let values: any = source;
    let length = 0;
    if (method !== undefined && method !== null) {
        requireCallable(method);
        const record = iterFromMethod(source, method);
        const list: unknown[] = [];
        for (;;) {
            const result = iterStep(record) as any;
            if (result.done) break;
            defineResult(list, list.length, result.value);
        }
        values = list;
        length = list.length;
    } else length = arrToLength(values.length); // ToObject: a primitive's reads go through its wrapper.
    const made = taCreateFrom(constructor, length);
    for (let k = 0; k < length; k++) {
        const value = values[k];
        made[k] = mapping ? invokeCallback(thisArg, mapfn, value, k) : value;
    }
    return made;
}

// %TypedArray%.of(...items) (23.2.2.2) with a constructor of the program's, or items to convert:
// items is the arguments' list.
export function taOf(constructor: unknown, items: unknown): unknown {
    const list = items as unknown[];
    const made = taCreateFrom(constructor, list.length);
    for (let k = 0; k < list.length; k++) made[k] = list[k];
    return made;
}
