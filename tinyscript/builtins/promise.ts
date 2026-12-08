// Promise's constructor, methods and combinators wherever they run guest code (ECMA-262 27.2): an
// executor, a species constructor, a thenable's then, a capability's resolve and reject, an iterator's
// steps. promise.c answers the plain cases in C and enters these; it keeps the promise records, the
// job queue and the function objects a promise hands out (resolving functions, a capability's
// executor, the combinators' element functions, finally's reactions and thunks), made by the
// privileged intrinsics prom_*. A capability record is an internal array [promise, resolve, reject],
// as promise.c keeps one. A combinator's mode is promise.c's ta_promise_combine_mode: 9 all, 10
// allSettled, 11 any, 12 race, 13 allKeyed, 14 allSettledKeyed.

function promIsObject(value: unknown): boolean {
    return (typeof value === "object" && value !== null) || typeof value === "function";
}

// NewPromiseCapability(C): %Promise%'s made in C, any other constructor's through its executor.
function promCapability(C: unknown): unknown[] {
    if (C === Promise) {
        const promise = prom_create(undefined, Promise);
        const functions = prom_resolving(promise) as unknown[];
        return [promise, functions[0], functions[1]];
    }
    if (!prom_constructor(C)) type_error("Promise capability requires a constructor");
    const record: unknown[] = [undefined, undefined, undefined];
    const promise = new (C as any)(prom_executor(record));
    if (typeof record[1] !== "function" || typeof record[2] !== "function") type_error("Promise resolve or reject function is not callable");
    record[0] = promise;
    return record;
}

// SpeciesConstructor(O, %Promise%).
function promSpecies(O: unknown): unknown {
    const C = (O as any).constructor;
    if (C === undefined) return Promise;
    if (!promIsObject(C)) type_error("object.constructor is not an object");
    const S = (C as any)[arr_symbol(-9) as symbol];
    if (S === undefined || S === null) return Promise;
    if (!prom_constructor(S)) type_error("object.constructor[Symbol.species] is not a constructor");
    return S;
}

// PromiseResolve(C, x).
function promResolve(C: unknown, x: unknown): unknown {
    if (prom_is(x) && (x as any).constructor === C) return x;
    const capability = promCapability(C);
    invokeCallback(undefined, capability[1], x);
    return capability[0];
}

// Invoke(V, "then", ...).
function promInvokeThen(value: unknown, onFulfilled: unknown, onRejected: unknown): unknown {
    const then = (value as any).then;
    requireCallable(then);
    return invokeCallback(value, then, onFulfilled, onRejected);
}

// The capability's promise, rejected with reason (IfAbruptRejectPromise).
function promRejectCapability(capability: unknown[], reason: unknown): unknown {
    invokeCallback(undefined, capability[2], reason);
    return capability[0];
}

// The executor's call of new Promise(executor), its promise and resolving functions made.
export function promExecute(promise: unknown, executor: unknown, resolve: unknown, reject: unknown): unknown {
    try {
        invokeCallback(undefined, executor, resolve, reject);
    } catch (e) {
        invokeCallback(undefined, reject, e);
    }
    return promise;
}

// new Promise(executor) whose new target's prototype is read by a getter or a Proxy's trap.
export function promConstruct(newTarget: unknown, executor: unknown): unknown {
    const promise = prom_create((newTarget as any).prototype, newTarget);
    const functions = prom_resolving(promise) as unknown[];
    return promExecute(promise, executor, functions[0], functions[1]);
}

// Promise.prototype.then (27.2.5.4) on a promise whose species is not %Promise%.
export function promThen(promise: unknown, onFulfilled: unknown, onRejected: unknown): unknown {
    const capability = promCapability(promSpecies(promise));
    prom_then(promise, capability, typeof onFulfilled === "function" ? onFulfilled : undefined,
        typeof onRejected === "function" ? onRejected : undefined);
    return capability[0];
}

// Promise.prototype.catch (27.2.5.1): Invoke(this, "then", undefined, onRejected).
export function promCatch(promise: unknown, onRejected: unknown): unknown {
    return promInvokeThen(promise, undefined, onRejected);
}

// Promise.prototype.finally (27.2.5.3), the receiver an object.
export function promFinally(promise: unknown, onFinally: unknown): unknown {
    const C = promSpecies(promise);
    if (typeof onFinally !== "function") return promInvokeThen(promise, onFinally, onFinally);
    const reactions = prom_finally(C, onFinally) as unknown[];
    return promInvokeThen(promise, reactions[0], reactions[1]);
}

// Then Finally and Catch Finally's steps: onFinally called, its result resolved with C, and the value
// passed on (or the reason thrown) by a thunk once that settles.
export function promFinallyReaction(C: unknown, onFinally: unknown, value: unknown, thrown: unknown): unknown {
    const result = invokeCallback(undefined, onFinally);
    const promise = promResolve(C, result);
    const then = (promise as any).then; // Invoke(promise, "then", « thunk »), one argument.
    requireCallable(then);
    return invokeCallback(promise, then, prom_thunk(value, thrown));
}

// Promise.resolve (27.2.4.7) where it can run guest code.
export function promResolveWith(C: unknown, x: unknown): unknown {
    return promResolve(C, x);
}

// Promise.reject (27.2.4.6) on a receiver that is not %Promise%.
export function promRejectWith(C: unknown, reason: unknown): unknown {
    return promRejectCapability(promCapability(C), reason);
}

// Promise.withResolvers on a receiver that is not %Promise%.
export function promWithResolvers(C: unknown): unknown {
    const capability = promCapability(C);
    return {promise: capability[0], resolve: capability[1], reject: capability[2]};
}

// Promise.try (27.2.4.8), the receiver an object: the callback's completion, then a promise rejected
// with what it threw, or PromiseResolve(C, what it returned), which a promise of C is unwrapped from.
export function promTry(C: unknown, callback: unknown, args: unknown): unknown {
    let value: unknown;
    try {
        value = invokeCallback(undefined, prom_static("Reflect.apply"), callback, undefined, args);
    } catch (e) {
        return promRejectWith(C, e);
    }
    return promResolve(C, value);
}

// The callback of a combinator's last element function: settle (resolve or reject) called.
export function promCallVoid(settle: unknown, value: unknown): unknown {
    invokeCallback(undefined, settle, value);
    return undefined;
}

// IteratorClose with a throw completion: what return does or throws is dropped.
function promCloseQuietly(iterator: unknown): void {
    try {
        const method = (iterator as any).return;
        if (method !== undefined && method !== null) invokeCallback(iterator, method);
    } catch (ignored) {
        // The original completion wins.
    }
}

// One element of a combinator: its slot in the values, C.resolve(value), and its then called with
// the mode's reactions. info is [mode, capability, values, remaining], remaining [count, keys].
function promCombineItem(info: unknown[], resolve: unknown, value: unknown, index: number): void {
    const mode = info[0], capability = info[1] as unknown[];
    if (mode !== 12) prom_list_push(info[2], undefined);
    const next = invokeCallback(info[4], resolve, value);
    let onFulfilled = capability[1], onRejected = capability[2];
    if (mode !== 12) {
        const remaining = info[3] as unknown[];
        remaining[0] = (remaining[0] as number) + 1;
        // Bit 1 an element's onFulfilled, bit 2 its onRejected; allSettled's two share one called flag.
        const which = (mode !== 11 ? 1 : 0) + (mode === 10 || mode === 11 || mode === 14 ? 2 : 0);
        const functions = prom_element(info, index, which) as unknown[];
        if (mode !== 11) onFulfilled = functions[0];
        if (which > 1) onRejected = functions[1];
    }
    promInvokeThen(next, onFulfilled, onRejected);
}

// Every element taken: race's promise; the others drop the initial count and, when every element has
// already settled, settle with what they combine (any: an AggregateError of the reasons).
function promCombineFinish(info: unknown[]): unknown {
    const mode = info[0], capability = info[1] as unknown[], remaining = info[3] as unknown[];
    if (mode === 12) return capability[0];
    remaining[0] = (remaining[0] as number) - 1;
    if (remaining[0] !== 0) return capability[0];
    if (mode === 11) return promRejectCapability(capability, prom_aggregate(info[2]));
    try {
        invokeCallback(undefined, capability[1], mode === 13 || mode === 14 ? prom_keyed(remaining[1], info[2]) : info[2]);
    } catch (e) {
        return promRejectCapability(capability, e);
    }
    return capability[0];
}

// Promise.all, allSettled, any and race (27.2.4.1 to 27.2.4.5), and the keyed combinators (Await
// Dictionary), on any receiver: an abrupt completion after the capability rejects its promise, and
// one of an element's resolve or then closes the iterator first.
export function promCombine(C: unknown, iterable: unknown, mode: unknown): unknown {
    const capability = promCapability(C);
    const keyed = mode === 13 || mode === 14;
    let resolve: unknown;
    let iterator: unknown;
    let next: unknown;
    let keys: unknown;
    try {
        resolve = (C as any).resolve;
        if (typeof resolve !== "function") type_error("Promise resolve is not a function");
        if (keyed) {
            if (!promIsObject(iterable)) type_error("The argument is not an object");
            keys = invokeCallback(undefined, prom_static("Reflect.ownKeys"), iterable);
        } else {
            const method = iterable === undefined || iterable === null ? undefined : (iterable as any)[arr_symbol(-4) as symbol];
            if (typeof method !== "function") type_error("Value is not iterable");
            iterator = invokeCallback(iterable, method);
            if (!promIsObject(iterator)) type_error("Iterator must be an object");
            next = (iterator as any).next;
        }
    } catch (e) {
        return promRejectCapability(capability, e);
    }
    const remaining: unknown[] = [1, keyed ? [] : undefined];
    const info: unknown[] = [mode, capability, [], remaining, C];
    if (keyed) return promCombineKeyed(info, resolve, iterable, keys as unknown[]);
    let index = 0;
    let done = false;
    while (!done) {
        let value: unknown;
        try {
            const result = invokeCallback(iterator, next);
            if (!promIsObject(result)) type_error("Iterator result must be an object");
            done = !!(result as any).done;
            if (!done) value = (result as any).value;
        } catch (e) {
            return promRejectCapability(capability, e);
        }
        if (!done) {
            try {
                promCombineItem(info, resolve, value, index);
            } catch (e) {
                promCloseQuietly(iterator);
                return promRejectCapability(capability, e);
            }
            index = index + 1;
        }
    }
    return promCombineFinish(info);
}

// The keyed combinators' entries: each own enumerable key's value, in the order of the keys.
function promCombineKeyed(info: unknown[], resolve: unknown, object: unknown, keys: unknown[]): unknown {
    const capability = info[1] as unknown[];
    const entries = (info[3] as unknown[])[1];
    let index = 0;
    for (let at = 0; at < keys.length; at++) {
        const key = keys[at];
        try {
            const descriptor = invokeCallback(undefined, prom_static("Reflect.getOwnPropertyDescriptor"), object, key);
            if (descriptor !== undefined && (descriptor as any).enumerable) {
                const value = (object as any)[key as PropertyKey];
                prom_list_push(entries, key);
                promCombineItem(info, resolve, value, index);
                index = index + 1;
            }
        } catch (e) {
            return promRejectCapability(capability, e);
        }
    }
    return promCombineFinish(info);
}

// An async-from-sync iterator's step (27.1.6.4) whose value's PromiseResolve runs guest code:
// handlers is [onFulfilled, onRejected, the sync iterator or true when done]. An abrupt PromiseResolve
// rejects promise, closing the iterator first when it was not done (closeOnRejection).
export function promFromSync(promise: unknown, value: unknown, handlers: unknown): unknown {
    const list = handlers as unknown[];
    let awaited: unknown;
    try {
        awaited = promResolve(Promise, value);
    } catch (e) {
        return promFromSyncClose(promise, e, list[2]);
    }
    prom_then(awaited, undefined, list[0], list[1]);
    return promise;
}

// The value of a step that was not done rejected: the sync iterator closed, then promise rejected.
export function promFromSyncClose(promise: unknown, error: unknown, iterator: unknown): unknown {
    if (promIsObject(iterator)) promCloseQuietly(iterator);
    prom_conclude(promise, error, true);
    return promise;
}
