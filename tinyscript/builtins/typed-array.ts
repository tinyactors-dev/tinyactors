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
