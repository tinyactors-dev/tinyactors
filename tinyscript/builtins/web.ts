// The Web platform's built-ins wherever they run guest code: EventTarget.prototype.dispatchEvent and
// AbortController.prototype.abort, whose listeners are the program's (DOM 2.9, 2.10, 3.1); Headers'
// and URLSearchParams' forEach; and, where C met guest code while it read an argument (a getter, a
// Proxy, an iterable other than an array, an object to convert to a string), the WebIDL conversions
// of that argument (WebIDL 3.2: dictionaries, records, sequences), after which C runs the call over
// the converted values through web_call. structuredClone's walk, where C met a getter, is here too
// (HTML 2.7.3). events.c keeps the targets, listeners and events, fetch.c, builtin-fetch.c,
// builtin-url.c and builtin-encoding.c the objects their constructors make, builtin-web.c the
// clone's leaves; the privileged intrinsics web_* are their leaves.

function webIsObject(value: unknown): boolean {
    return (typeof value === "object" && value !== null) || typeof value === "function";
}

// CreateDataPropertyOrThrow(target, key, value) of a string key.
function webDefine(target: unknown, key: unknown, value: unknown): void {
    const descriptor: any = {};
    descriptor.value = value;
    descriptor.writable = true;
    descriptor.enumerable = true;
    descriptor.configurable = true;
    if (!invokeCallback(undefined, prom_static("Reflect.defineProperty"), target, key, descriptor)) type_error("Cannot define the property");
}

// The inner invoke of one dispatch (DOM 2.10) at a target with no parent: its capture listeners, then
// the others. A listener's exception is kept in errors ([thrown, error], the first one) and the
// dispatch goes on. The result is whether the event was not cancelled.
function webInvoke(target: unknown, event: unknown, trusted: unknown, errors: unknown[]): unknown {
    const list = web_event_begin(target, event, trusted) as unknown[];
    if (list !== undefined) {
        for (let pass = 0; pass < 2; pass++) {
            let stopped = false;
            for (let i = 0; i < list.length; i++) {
                const listener = list[i] as unknown[];
                const status = web_listener(event, target, listener, pass === 1) as number;
                if (status === 1) {
                    stopped = true;
                    break;
                }
                if (status !== 2) continue;
                let cancel = false;
                try {
                    const callback = listener[1];
                    // An event handler, as onabort (events.c, TA_LISTENER_HANDLER).
                    const handler = ((listener[2] as number) & 16) !== 0;
                    if (typeof callback === "function") {
                        const result = invokeCallback(target, callback, event);
                        cancel = handler && result === false;
                    } else if (!handler) {
                        const method = (callback as any).handleEvent;
                        if (typeof method !== "function") type_error("The listener's handleEvent is not a function");
                        invokeCallback(callback, method, event);
                    }
                } catch (error) {
                    if (errors[0] !== true) {
                        errors[0] = true;
                        errors[1] = error;
                    }
                }
                web_called(event, cancel);
            }
            if (stopped) break;
        }
    }
    return web_event_end(event);
}

// dispatchEvent(event), the target and the event checked by events.c: with no host to report a
// listener's exception to, the first is thrown once every listener ran.
export function webDispatch(target: unknown, event: unknown): unknown {
    const errors: unknown[] = [false, undefined];
    const result = webInvoke(target, event, false, errors);
    if (errors[0] === true) throw errors[1];
    return result;
}

// AbortController.prototype.abort(reason): the signal and its dependents aborted (web_abort answers
// the signals it aborted, in order, or undefined), then a trusted abort event dispatched at each.
export function webAbort(controller: unknown, reason: unknown): unknown {
    const queue = web_abort(controller, reason) as unknown[];
    const errors: unknown[] = [false, undefined];
    if (queue !== undefined)
        for (let i = 0; i < queue.length; i++) webInvoke(queue[i], web_abort_event(undefined), true, errors);
    if (errors[0] === true) throw errors[1];
    return undefined;
}

// Headers.prototype.forEach and URLSearchParams.prototype.forEach(callback, thisArg), the receiver
// checked: each pair of the list as it is at each step, (value, name, list).
export function webForEach(list: unknown, callback: unknown, thisArg: unknown): unknown {
    if (typeof callback !== "function") type_error("The callback is not a function");
    let pair = web_pair(list, 0) as unknown[];
    for (let i = 1; pair !== undefined; i++) {
        invokeCallback(thisArg, callback, pair[1], pair[0], list);
        pair = web_pair(list, i) as unknown[];
    }
    return undefined;
}

// A sequence<T> (WebIDL 3.2.20): an object's iteration into a new array; a TypeError for a value that
// is no object or has no @@iterator.
function webSequence(value: unknown, message: string): unknown[] {
    if (!webIsObject(value)) type_error(message);
    const method = (value as any)[arr_symbol(-4) as symbol];
    if (method === undefined || method === null) type_error(message);
    requireCallable(method);
    const record = iterFromMethod(value, method);
    const list: unknown[] = [];
    let result = iterStep(record) as any;
    while (!result.done) {
        list[list.length] = result.value;
        result = iterStep(record) as any;
    }
    return list;
}

// The union of sequence<sequence<String>> and record<String, String> of Headers' and
// URLSearchParams' init (Fetch 5.2, URL 6.2): an array of [name, value] arrays of strings, each
// converted as it is read; a record's keys its own enumerable ones, a Symbol a TypeError.
function webPairs(init: unknown, message: string): unknown[] {
    const pairs: unknown[] = [];
    const method = (init as any)[arr_symbol(-4) as symbol];
    if (method !== undefined && method !== null) {
        const items = webSequence(init, message);
        for (let i = 0; i < items.length; i++) {
            const pair = webSequence(items[i], message);
            if (pair.length !== 2) type_error(message);
            pairs[pairs.length] = [`${pair[0]}`, `${pair[1]}`];
        }
        return pairs;
    }
    const keys = invokeCallback(undefined, prom_static("Reflect.ownKeys"), init) as unknown[];
    for (let i = 0; i < keys.length; i++) {
        const key = keys[i];
        const descriptor = invokeCallback(undefined, prom_static("Reflect.getOwnPropertyDescriptor"), init, key) as any;
        if (descriptor === undefined || !descriptor.enumerable) continue;
        const name = `${key as string}`;
        pairs[pairs.length] = [name, `${(init as any)[key as string]}`];
    }
    return pairs;
}

// A dictionary (WebIDL 3.2.18): each member read once, in the order of names (an inherited
// dictionary's first, each in lexicographic order), into a new object of data properties C reads
// without a call. A value that is no object is left to C, which answers it.
function webDictionary(value: unknown, names: string[]): unknown {
    if (!webIsObject(value)) return value;
    const plain: any = {};
    for (let i = 0; i < names.length; i++) {
        const member = (value as any)[names[i]];
        if (member !== undefined) webDefine(plain, names[i], member);
    }
    return plain;
}

// A HeadersInit member, unless it is a Headers, which C copies.
function webHeadersInit(value: unknown): unknown {
    if (!webIsObject(value) || web_brand(value) === 1) return value;
    return webPairs(value, "Each header pair must be an iterable [name, value] tuple");
}

// RequestInit or ResponseInit, as webDictionary reads it, its headers converted as they are read
// (WebIDL converts each member before it reads the next).
function webFetchInit(value: unknown, request: boolean): unknown {
    const names = request ? ["body", "cache", "credentials", "duplex", "headers", "integrity", "keepalive", "method", "mode",
        "priority", "redirect", "referrer", "referrerPolicy", "signal", "window"] : ["headers", "status", "statusText"];
    if (!webIsObject(value)) return value;
    const plain: any = {};
    for (let i = 0; i < names.length; i++) {
        const member = (value as any)[names[i]];
        if (member !== undefined) webDefine(plain, names[i], names[i] === "headers" ? webHeadersInit(member) : member);
    }
    return plain;
}

// The argument at index of the call's list converted by convert, when the call has it.
function webConvert(list: unknown[], index: number, value: unknown): void {
    if (index < list.length) list[index] = value;
}

// A call C left where it met guest code while it read an argument, by kind (builtin-web.c,
// ta_web_kind): that argument converted here, then the native called (or constructed, for a
// newTarget) over the converted values by web_call, where C reads them without a call.
export function webNormalize(kind: unknown, native: unknown, receiver: unknown, args: unknown, newTarget: unknown): unknown {
    const list = args as unknown[];
    const first = list[0], second = list[1];
    if (kind === 0) {
        if (webIsObject(first)) webConvert(list, 0, webHeadersInit(first));
    } else if (kind === 1) {
        if (webIsObject(first) && web_brand(first) !== 2) webConvert(list, 0, webPairs(first, "Each query pair must be an iterable [name, value] tuple"));
    } else if (kind === 2) {
        webConvert(list, 1, webDictionary(second, ["bubbles", "cancelable", "composed"]));
    } else if (kind === 3) {
        const init = webDictionary(second, ["bubbles", "cancelable", "composed", "data", "lastEventId", "origin", "ports", "source"]);
        if (webIsObject(init) && (init as any).ports !== undefined && webIsObject((init as any).ports))
            webDefine(init, "ports", webSequence((init as any).ports, "The ports option is not iterable"));
        webConvert(list, 1, init);
    } else if (kind === 4) {
        webConvert(list, 1, webFetchInit(second, true));
    } else if (kind === 5) {
        webConvert(list, 1, webFetchInit(second, false));
    } else if (kind === 6) {
        webConvert(list, 1, webDictionary(second, ["fatal", "ignoreBOM"]));
    } else if (kind === 7) {
        webConvert(list, 1, webDictionary(second, ["stream"]));
    } else if (kind === 8) {
        webConvert(list, 2, webDictionary(list[2], ["capture", "once", "passive", "signal"]));
    } else if (kind === 9) {
        webConvert(list, 2, webDictionary(list[2], ["capture"]));
    } else if (kind === 10) {
        if (webIsObject(first)) webConvert(list, 0, webSequence(first, "AbortSignal.any: the signals are not iterable"));
    } else if (kind === 11) {
        return webStructuredClone(first, second);
    } else if (kind === 12) { // Response.json(data, init): the data serialized by JSON.stringify.
        const text = invokeCallback(undefined, prom_static("JSON.stringify"), first);
        if (typeof text !== "string") type_error("The data is not JSON serializable");
        return web_response_json(text, webFetchInit(second, false));
    }
    return web_call(native, receiver, list, newTarget);
}

// structuredClone(value, {transfer}) (HTML 2.7.10): the transfer list read and checked, each
// ArrayBuffer's copy noted in memory before the walk, so a reference to it is to the copy; each
// detached after it.
function webStructuredClone(value: unknown, options: unknown): unknown {
    let transfer: unknown[] = [];
    if (options !== undefined && options !== null) {
        if (!webIsObject(options)) type_error("The options are not an object");
        const list = (options as any).transfer;
        if (list !== undefined) transfer = webSequence(list, "The transfer option is not iterable");
    }
    const memory = web_memo(undefined, undefined);
    for (let i = 0; i < transfer.length; i++) {
        const buffer = transfer[i];
        if (web_clone_kind(buffer) !== 8) throw web_exception("DataCloneError", "Only ArrayBuffers can be transferred.");
        if (web_memo(memory, buffer) !== undefined) throw web_exception("DataCloneError", "An ArrayBuffer is listed twice in the transfer list.");
        web_memo_put(memory, buffer, web_clone_single(buffer));
    }
    const copy = webClone(value, memory);
    for (let i = 0; i < transfer.length; i++) web_detach(transfer[i]);
    return copy;
}

// StructuredSerializeInternal and StructuredDeserialize in one walk (HTML 2.7.3, 2.7.6), by the
// value's kind (builtin-web.c, ta_web_clone_kinds): 0 a primitive, as it is; 2 an ordinary object
// and 3 an array, each own enumerable string-keyed property read with Get; 4 an error; 5 a Map and
// 6 a Set; 8 an ArrayBuffer; 9 a typed array or DataView, its buffer cloned through memory; any
// other, 7, cloned by C alone (a Date, a RegExp, a wrapper, a DOMException, a SharedArrayBuffer), or
// its DataCloneError. memory maps each source object to its copy, noted before the copy's members.
function webClone(value: unknown, memory: unknown): unknown {
    const kind = web_clone_kind(value) as number;
    if (kind === 0) return value;
    const seen = web_memo(memory, value);
    if (seen !== undefined) return seen;
    if (kind === 2 || kind === 3) {
        const copy: any = kind === 3 ? [] : {};
        if (kind === 3) copy.length = (value as unknown[]).length;
        web_memo_put(memory, value, copy);
        const keys = invokeCallback(undefined, prom_static("Object.keys"), value) as unknown[];
        for (let i = 0; i < keys.length; i++) {
            const key = keys[i] as string;
            if (!invokeCallback(undefined, prom_static("Object.hasOwn"), value, key)) continue;
            webDefine(copy, key, webClone((value as any)[key], memory));
        }
        return copy;
    }
    if (kind === 4) {
        const name = (value as any).name;
        const getOwn = prom_static("Reflect.getOwnPropertyDescriptor");
        const message = invokeCallback(undefined, getOwn, value, "message") as any;
        // IsDataDescriptor: a data descriptor has writable; an accessor's message is not read.
        const text = message !== undefined && message.writable !== undefined ? `${message.value}` : undefined;
        const copy = web_error(name, text);
        web_memo_put(memory, value, copy);
        const cause = invokeCallback(undefined, getOwn, value, "cause") as any;
        if (cause !== undefined && cause.writable !== undefined) {
            const descriptor: any = {};
            descriptor.value = webClone(cause.value, memory);
            descriptor.writable = true;
            descriptor.configurable = true;
            invokeCallback(undefined, prom_static("Reflect.defineProperty"), copy, "cause", descriptor);
        }
        return copy;
    }
    if (kind === 5 || kind === 6) {
        const entries = web_clone_entries(value) as unknown[];
        const copy = web_clone_table(value, undefined);
        web_memo_put(memory, value, copy);
        const cloned: unknown[] = [];
        for (let i = 0; i < entries.length; i++) cloned[i] = webClone(entries[i], memory);
        web_clone_table(copy, cloned);
        return copy;
    }
    if (kind === 9) {
        const buffer = webClone(web_view_buffer(value), memory);
        const copy = web_view_make(value, buffer);
        web_memo_put(memory, value, copy);
        return copy;
    }
    const copy = web_clone_single(value);
    web_memo_put(memory, value, copy);
    return copy;
}
