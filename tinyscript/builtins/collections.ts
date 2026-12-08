// Map, Set, WeakMap and WeakSet made from an iterable whose iteration or adder is the program's
// (AddEntriesFromIterable, 24.1.1.2), and Set.prototype's union, intersection, difference,
// symmetricDifference, isSubsetOf, isSupersetOf and isDisjointFrom with a set-like other than a
// plain Set (24.2.4). The C paths keep a plain array or Set with the intrinsic adder, and a Set as
// the set-like (src/builtin-collection.c). A Set's own elements are read through the coll_set_*
// leaves, by index, so a has that changes this Set is seen as the specification sees it.

// The collection made empty by the constructor, filled from the iterable by its adder. An entry point
// takes every parameter as unknown: C passes tagged values.
// The same, for a new target that is a Proxy (native.c): the constructor makes the collection
// with no iterable, reading the prototype through the Proxy's get trap, before the fill.
export function collConstructFill(constructor: unknown, newTarget: unknown, iterable: unknown, isMap: unknown): unknown {
    return collFill(invokeCallback(undefined, arr_native("Reflect.construct"), constructor, [], newTarget), iterable, isMap);
}

export function collFill(collection: unknown, iterable: unknown, isMap: unknown): unknown {
    const map = isMap === true;
    const adder = map ? (collection as any).set : (collection as any).add;
    requireCallable(adder);
    const record = iterOpen(iterable);
    for (;;) {
        const result = iterStep(record) as any;
        if (result.done) return collection;
        const item = result.value;
        try {
            if (map) {
                if (!iterIsObject(item)) type_error("Iterator value is not an entry object");
                invokeCallback(collection, adder, (item as any)[0], (item as any)[1]);
            } else {
                invokeCallback(collection, adder, item);
            }
        } catch (error) {
            iterCloseThrow(record, error);
        }
    }
}

// GetSetRecord(obj): [obj, size, has, keys].
function collSetRecord(other: unknown): unknown[] {
    if (!iterIsObject(other)) type_error("The set-like argument is not an object");
    const raw = (other as any).size;
    const number = +(raw as number);
    if (number !== number) type_error("The set-like's size is not a number");
    const size = number === Infinity || number === -Infinity ? number : number - (number % 1) + 0;
    if (size < 0) arr_range_error("The set-like's size is negative");
    const has = (other as any).has;
    if (typeof has !== "function") type_error("The set-like's has is not a function");
    const keys = (other as any).keys;
    if (typeof keys !== "function") type_error("The set-like's keys is not a function");
    return [other, size, has, keys];
}

// GetIteratorFromMethod(obj, keys), as GetKeysIterator.
function collKeys(record: unknown[]): unknown[] {
    const iterator = invokeCallback(record[0], record[3]);
    if (!iterIsObject(iterator)) type_error("The set-like's keys returned no iterator");
    const next = (iterator as any).next;
    if (typeof next !== "function") type_error("The set-like's keys iterator has no next method");
    return [iterator, next];
}

// The set-like's has, its answer as a boolean.
function collHas(record: unknown[], element: unknown): boolean {
    return !!invokeCallback(record[0], record[2], element);
}

// One of Set.prototype's set methods, by mode: 0 union, 1 intersection, 2 difference,
// 3 symmetricDifference, 4 isSubsetOf, 5 isSupersetOf, 6 isDisjointFrom.
export function collSetMethod(receiver: unknown, other: unknown, method: unknown): unknown {
    const mode = method as number;
    const self = coll_set_value(receiver);
    const record = collSetRecord(other);
    const theirs = record[1] as number;
    const mine = coll_set_size(self) as number;
    if (mode === 4 && mine > theirs) return false;
    if (mode === 5 && mine < theirs) return false;
    // difference and intersection make their result before has or keys runs; union and
    // symmetricDifference copy this Set once keys and its next are read (24.2.4.5, 24.2.4.15).
    let result = mode === 1 || mode === 2 ? coll_set_new(mode === 1 ? undefined : self) : undefined;
    // Walk this Set, calling has with each element: difference walks its copy (24.2.4.5 step 5).
    if (mode === 4 || ((mode === 1 || mode === 2 || mode === 6) && mine <= theirs)) {
        const walked = mode === 2 ? coll_set_new(self) : self;
        for (let index = coll_set_next(walked, 0) as number; index >= 0; index = coll_set_next(walked, index + 1) as number) {
            const element = coll_set_element(walked, index);
            const inOther = collHas(record, element);
            if (mode === 4 && !inOther) return false;
            if (mode === 6 && inOther) return false;
            if (inOther && mode === 1) coll_set_put(result, element, true);
            if (inOther && mode === 2) coll_set_put(result, element, false);
        }
        return mode <= 3 ? result : true;
    }
    // Walk the set-like's keys.
    const keys = collKeys(record);
    if (mode === 0 || mode === 3) result = coll_set_new(self);
    for (;;) {
        const step = iterStep(keys) as any;
        if (step.done) return mode <= 3 ? result : true;
        let value = step.value;
        if (value === 0) value = 0; // -0 as +0.
        const inThis = coll_set_has(self, value);
        if ((mode === 5 && !inThis) || (mode === 6 && inThis)) {
            iterClose(keys);
            return false;
        }
        if (mode === 0) coll_set_put(result, value, true);
        else if (mode === 1 && inThis) coll_set_put(result, value, true);
        else if (mode === 2) coll_set_put(result, value, false);
        else if (mode === 3) coll_set_put(result, value, !inThis);
    }
}

// Map.prototype.forEach and Set.prototype.forEach (24.1.3.5, 24.2.3.6) from the cursor where the C
// loop stopped (src/visit.c): cursor is [after, hint, value, key], coll_entry's, which reads the
// table again at each entry, so an entry the callback adds is visited and one it deletes is not.
export function collForEach(collection: unknown, callback: unknown, thisArg: unknown, receiver: unknown, cursor: unknown): unknown {
    while (coll_entry(collection, cursor)) {
        const at = cursor as unknown[];
        invokeCallback(thisArg, callback, at[2], at[3], receiver);
    }
    return undefined;
}

// getOrInsertComputed of a Map or a WeakMap (24.1.3.8, 24.3.3.4) for a missing key (-0 as +0
// already): the callback's value, stored for the key over an entry the callback added.
export function collCompute(collection: unknown, key: unknown, callback: unknown): unknown {
    const value = invokeCallback(undefined, callback, key);
    coll_put(collection, key, value);
    return value;
}
