// DisposableStack.prototype.use and dispose, AsyncDisposableStack.prototype.use and disposeAsync
// (ES2026 27.3.3, 27.4.3). A stack's [[DisposeCapability]] is an internal array of its resources,
// three values each: the value, the method, and how the method is called (src/builtin-disposable.c):
// 0 on the value (use), 1 with the value (adopt), 2 with nothing (defer), 3 on the value without
// awaiting its result (an async stack's use whose method is a @@dispose), 4 no method (an async
// stack's use of null or undefined, one await at the end). disp_list(stack, mode) answers the list,
// its mode's bits: 1 the async brand, 2 take it (the stack is disposed), 4 undefined once disposed in
// place of the ReferenceError. A dispose method's getter and each method run as calls of this frame.

// AddDisposableResource: the resource pushed after the list's last.
function dispPush(list: unknown, value: unknown, method: unknown, how: number): void {
    const resources = list as unknown[];
    defineResult(resources, resources.length, value);
    defineResult(resources, resources.length, method);
    defineResult(resources, resources.length, how);
}

// use(value) (27.3.3.6, 27.4.3.6): GetDisposeMethod, then the resource added to a stack that a getter
// did not dispose of meanwhile.
function dispUseOn(stack: unknown, value: unknown, async: boolean): unknown {
    const mode = async ? 1 : 0;
    const list = disp_list(stack, mode);
    if (value === undefined || value === null) {
        if (async) dispPush(list, undefined, undefined, 4);
        return value;
    }
    if (typeof value !== "object" && typeof value !== "function") type_error("use: the value is not an object");
    let how = 0;
    let method = async ? (value as any)[arr_symbol(-15) as symbol] : (value as any)[arr_symbol(-14) as symbol];
    if (async && (method === undefined || method === null)) {
        method = (value as any)[arr_symbol(-14) as symbol];
        how = 3;
    }
    if (method === undefined || method === null) type_error("use: the value has no dispose method");
    if (typeof method !== "function") type_error("use: the value's dispose method is not a function");
    const live = disp_list(stack, mode + 4);
    if (live !== undefined) dispPush(live, value, method, how);
    return value;
}

export function dispUse(stack: unknown, value: unknown): unknown {
    return dispUseOn(stack, value, false);
}

export function dispUseAsync(stack: unknown, value: unknown): unknown {
    return dispUseOn(stack, value, true);
}

// The resource's method called as its how says.
function dispCall(value: unknown, method: unknown, how: unknown): unknown {
    if (how === 1) return invokeCallback(undefined, method, value);
    if (how === 2) return invokeCallback(undefined, method);
    return invokeCallback(value, method);
}

// dispose() (27.3.3.3): DisposeResources, the last resource first; each error after the first wraps
// the kept one as a SuppressedError.
export function dispDispose(stack: unknown): unknown {
    const list = disp_list(stack, 6) as unknown[];
    if (list === undefined) return undefined;
    let thrown = false;
    let error: unknown = undefined;
    for (let at = list.length - 3; at >= 0; at -= 3) {
        try {
            dispCall(list[at], list[at + 1], list[at + 2]);
        } catch (caught) {
            error = thrown ? disp_suppressed(caught, error) : caught;
            thrown = true;
        }
    }
    if (thrown) throw error;
    return undefined;
}

// disposeAsync() (27.4.3.3): DisposeResources for async-dispose resources, each result awaited; a
// @@dispose's result is not, but its wrapper's promise is, so it awaits undefined; a resource with no
// method owes one await that no other paid.
export async function dispDisposeAsync(stack: unknown): Promise<undefined> {
    const list = disp_list(stack, 7) as unknown[];
    if (list === undefined) return undefined;
    let thrown = false;
    let error: unknown = undefined;
    let needsAwait = false;
    let hasAwaited = false;
    for (let at = list.length - 3; at >= 0; at -= 3) {
        const how = list[at + 2];
        if (how === 4) {
            needsAwait = true;
            continue;
        }
        let result: unknown = undefined;
        try {
            result = dispCall(list[at], list[at + 1], how);
        } catch (caught) {
            error = thrown ? disp_suppressed(caught, error) : caught;
            thrown = true;
            if (how !== 3) continue;
        }
        hasAwaited = true;
        try {
            await (how === 3 ? undefined : result);
        } catch (caught) {
            error = thrown ? disp_suppressed(caught, error) : caught;
            thrown = true;
        }
    }
    if (needsAwait && !hasAwaited) await undefined;
    if (thrown) throw error;
    return undefined;
}
