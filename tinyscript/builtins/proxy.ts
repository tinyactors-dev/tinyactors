// Proxy exotic objects' internal methods (ECMA-262 10.5). Each reads its trap from the handler
// with an ordinary Get, so a handler that is itself a Proxy, or a trap that is a getter, runs as
// guest code; with no trap it forwards to its target's own internal method (builtins/object.ts),
// which may be a Proxy's in turn. Every invariant is checked against the target through the same
// internal methods, so a target that is a Proxy answers by its traps too.

// ValidateNonRevokedProxy (10.5.14) and the handler.
function proxyHandlerOf(proxy: unknown): unknown {
    const handler = proxy_handler(proxy);
    if (handler === null) type_error("Cannot perform an operation on a proxy that has been revoked");
    return handler;
}

// GetMethod(handler, name) (7.3.10).
function proxyTrap(handler: unknown, name: unknown): unknown {
    const trap = objGet(handler, name, handler);
    if (trap === undefined || trap === null) return undefined;
    if (typeof trap !== "function") type_error("A Proxy handler's trap is not a function");
    return trap;
}

// IsCompatiblePropertyDescriptor (10.1.6.2): ValidateAndApplyPropertyDescriptor with no object.
function proxyCompatible(extensible: boolean, descriptor: any, current: any): boolean {
    if (current === undefined) return extensible;
    if (current.configurable) return true;
    if ("configurable" in descriptor && descriptor.configurable) return false;
    if ("enumerable" in descriptor && descriptor.enumerable !== current.enumerable) return false;
    const generic = !("get" in descriptor || "set" in descriptor || "value" in descriptor || "writable" in descriptor);
    if (generic) return true;
    const held = "get" in current || "set" in current, accessor = "get" in descriptor || "set" in descriptor;
    if (held !== accessor) return false;
    if (held) {
        if ("get" in descriptor && !objSameValue(descriptor.get, current.get)) return false;
        if ("set" in descriptor && !objSameValue(descriptor.set, current.set)) return false;
        return true;
    }
    if (!current.writable) {
        if ("writable" in descriptor && descriptor.writable) return false;
        if ("value" in descriptor && !objSameValue(descriptor.value, current.value)) return false;
    }
    return true;
}

// [[GetPrototypeOf]] (10.5.1).
function proxyGetPrototypeOf(proxy: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "getPrototypeOf");
    if (trap === undefined) return objGetPrototypeOf(target);
    const prototype = invokeCallback(handler, trap, target);
    if (prototype !== null && !objIsObject(prototype)) type_error("'getPrototypeOf' on proxy: trap returned neither object nor null");
    if (objIsExtensible(target)) return prototype;
    if (!objSameValue(prototype, objGetPrototypeOf(target)))
        type_error("'getPrototypeOf' on proxy: proxy target is non-extensible but the trap did not return its actual prototype");
    return prototype;
}

// [[SetPrototypeOf]](V) (10.5.2).
function proxySetPrototypeOf(proxy: unknown, prototype: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "setPrototypeOf");
    if (trap === undefined) return objSetPrototypeOf(target, prototype);
    if (!invokeCallback(handler, trap, target, prototype)) return false;
    if (objIsExtensible(target)) return true;
    if (!objSameValue(prototype, objGetPrototypeOf(target)))
        type_error("'setPrototypeOf' on proxy: trap returned truish for setting a new prototype on the non-extensible proxy target");
    return true;
}

// [[IsExtensible]] (10.5.3).
function proxyIsExtensible(proxy: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "isExtensible");
    if (trap === undefined) return objIsExtensible(target);
    const result = !!invokeCallback(handler, trap, target);
    if (result !== objIsExtensible(target))
        type_error("'isExtensible' on proxy: trap result does not reflect extensibility of proxy target");
    return result;
}

// [[PreventExtensions]] (10.5.4).
function proxyPreventExtensions(proxy: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "preventExtensions");
    if (trap === undefined) return objPreventExtensions(target);
    const result = !!invokeCallback(handler, trap, target);
    if (result && objIsExtensible(target)) type_error("'preventExtensions' on proxy: trap returned truish but the proxy target is extensible");
    return result;
}

// [[GetOwnProperty]](P) (10.5.5): a descriptor with no prototype, or undefined.
function proxyGetOwnProperty(proxy: unknown, key: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "getOwnPropertyDescriptor");
    if (trap === undefined) return objGetOwnProperty(target, key);
    const answer = invokeCallback(handler, trap, target, key);
    if (answer !== undefined && !objIsObject(answer))
        type_error("'getOwnPropertyDescriptor' on proxy: trap returned neither object nor undefined");
    const current = objGetOwnProperty(target, key);
    if (answer === undefined) {
        if (current === undefined) return undefined;
        if (!current.configurable) type_error("'getOwnPropertyDescriptor' on proxy: trap returned undefined for a non-configurable property of the target");
        if (!objIsExtensible(target)) type_error("'getOwnPropertyDescriptor' on proxy: trap returned undefined for a property of a non-extensible target");
        return undefined;
    }
    const extensible = objIsExtensible(target);
    const descriptor = objToDescriptor(answer) as any;
    // CompletePropertyDescriptor (6.2.6.6).
    if (!("get" in descriptor || "set" in descriptor)) {
        if (!("value" in descriptor)) descriptor.value = undefined;
        if (!("writable" in descriptor)) descriptor.writable = false;
    } else {
        if (!("get" in descriptor)) descriptor.get = undefined;
        if (!("set" in descriptor)) descriptor.set = undefined;
    }
    if (!("enumerable" in descriptor)) descriptor.enumerable = false;
    if (!("configurable" in descriptor)) descriptor.configurable = false;
    if (!proxyCompatible(extensible, descriptor, current))
        type_error("'getOwnPropertyDescriptor' on proxy: trap returned a descriptor incompatible with the target's property");
    if (!descriptor.configurable) {
        if (current === undefined || current.configurable)
            type_error("'getOwnPropertyDescriptor' on proxy: trap reported non-configurability for a property that is configurable or absent on the target");
        if ("writable" in descriptor && !descriptor.writable && current.writable)
            type_error("'getOwnPropertyDescriptor' on proxy: trap reported a non-configurable, non-writable property the target holds writable");
    }
    return descriptor;
}

// [[DefineOwnProperty]](P, Desc) (10.5.6), Desc a descriptor with no prototype.
function proxyDefineOwnProperty(proxy: unknown, key: unknown, descriptor: any): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "defineProperty");
    if (trap === undefined) return objDefineOwnProperty(target, key, descriptor);
    if (!invokeCallback(handler, trap, target, key, objFromDescriptor(descriptor))) return false;
    const current = objGetOwnProperty(target, key);
    const extensible = objIsExtensible(target);
    const fixing = "configurable" in descriptor && !descriptor.configurable;
    if (current === undefined) {
        if (!extensible) type_error("'defineProperty' on proxy: trap returned truish for adding a property to a non-extensible target");
        if (fixing) type_error("'defineProperty' on proxy: trap returned truish for defining a non-configurable property the target does not have");
        return true;
    }
    if (!proxyCompatible(extensible, descriptor, current))
        type_error("'defineProperty' on proxy: trap returned truish for a definition the target's property does not allow");
    if (fixing && current.configurable)
        type_error("'defineProperty' on proxy: trap returned truish for defining a non-configurable property that is configurable on the target");
    if (objIsDataDescriptor(current) && !current.configurable && current.writable && "writable" in descriptor && !descriptor.writable)
        type_error("'defineProperty' on proxy: trap returned truish for making a non-configurable writable property non-writable");
    return true;
}

// [[HasProperty]](P) (10.5.7).
function proxyHas(proxy: unknown, key: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "has");
    if (trap === undefined) return objHasProperty(target, key);
    const result = !!invokeCallback(handler, trap, target, key);
    if (!result) {
        const current = objFixedOwn(target, key, true);
        if (current !== undefined) {
            if (!current.configurable) type_error("'has' on proxy: trap returned falsish for a non-configurable property of the target");
            if (!objIsExtensible(target)) type_error("'has' on proxy: trap returned falsish for a property of a non-extensible target");
        }
    }
    return result;
}

// [[Get]](P, Receiver) (10.5.8).
function proxyGet(proxy: unknown, key: unknown, receiver: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "get");
    if (trap === undefined) return objGet(target, key, receiver);
    const value = invokeCallback(handler, trap, target, key, receiver);
    const current = objFixedOwn(target, key, false);
    if (current !== undefined && !current.configurable) {
        if (objIsDataDescriptor(current) && !current.writable && !objSameValue(value, current.value))
            type_error("'get' on proxy: the trap's value differs from the target's non-writable, non-configurable property");
        if (objIsAccessorDescriptor(current) && current.get === undefined && value !== undefined)
            type_error("'get' on proxy: the target's non-configurable accessor has no getter, so the trap must answer undefined");
    }
    return value;
}

// [[Set]](P, V, Receiver) (10.5.9).
function proxySet(proxy: unknown, key: unknown, value: unknown, receiver: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "set");
    if (trap === undefined) return objSet(target, key, value, receiver);
    if (!invokeCallback(handler, trap, target, key, value, receiver)) return false;
    const current = objFixedOwn(target, key, false);
    if (current !== undefined && !current.configurable) {
        if (objIsDataDescriptor(current) && !current.writable && !objSameValue(value, current.value))
            type_error("'set' on proxy: the target's non-writable, non-configurable property cannot change");
        if (objIsAccessorDescriptor(current) && current.set === undefined)
            type_error("'set' on proxy: the target's non-configurable accessor has no setter");
    }
    return true;
}

// [[Delete]](P) (10.5.10).
function proxyDelete(proxy: unknown, key: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "deleteProperty");
    if (trap === undefined) return objDelete(target, key);
    if (!invokeCallback(handler, trap, target, key)) return false;
    const current = objFixedOwn(target, key, true);
    if (current === undefined) return true;
    if (!current.configurable) type_error("'deleteProperty' on proxy: trap returned truish for a non-configurable property of the target");
    if (!objIsExtensible(target)) type_error("'deleteProperty' on proxy: trap returned truish for a property of a non-extensible target");
    return true;
}

// [[OwnPropertyKeys]] (10.5.11).
function proxyOwnKeys(proxy: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "ownKeys");
    if (trap === undefined) return objOwnKeys(target);
    const answer = invokeCallback(handler, trap, target);
    // CreateListFromArrayLike(answer, property-key) (7.3.18), duplicates refused.
    if (!objIsObject(answer)) type_error("CreateListFromArrayLike called on non-object");
    const length = objToLength(objGet(answer, "length", answer));
    const keys: unknown[] = [];
    const seen = objRecord(), seenSymbols: unknown[] = [];
    for (let index = 0; index < length; ++index) {
        const key = objGet(answer, String(index), answer);
        if (typeof key === "string") {
            if (key in seen) type_error("'ownKeys' on proxy: trap returned duplicate entries");
            seen[key] = true;
        } else if (typeof key === "symbol") {
            if (proxyIndexOf(seenSymbols, key) >= 0) type_error("'ownKeys' on proxy: trap returned duplicate entries");
            seenSymbols[seenSymbols.length] = key;
        } else type_error("'ownKeys' on proxy: trap result elements must be strings or symbols");
        keys[keys.length] = key;
    }
    const extensible = objIsExtensible(target);
    const targetKeys = objOwnKeys(target);
    const fixedKeys: unknown[] = [], freeKeys: unknown[] = [];
    for (let index = 0; index < targetKeys.length; ++index) {
        const key = targetKeys[index];
        const current = objGetOwnProperty(target, key);
        if (current !== undefined && !current.configurable) fixedKeys[fixedKeys.length] = key;
        else freeKeys[freeKeys.length] = key;
    }
    if (extensible && fixedKeys.length === 0) return keys;
    // The trap's keys hold no duplicate and neither do the target's, so each target key the
    // result lists is matched once: a lookup in the keys seen, not a search of the result.
    let remaining = keys.length;
    for (let index = 0; index < fixedKeys.length; ++index) {
        if (!proxyListed(seen, seenSymbols, fixedKeys[index])) type_error("'ownKeys' on proxy: trap result did not include a non-configurable key of the target");
        --remaining;
    }
    if (extensible) return keys;
    for (let index = 0; index < freeKeys.length; ++index) {
        if (!proxyListed(seen, seenSymbols, freeKeys[index])) type_error("'ownKeys' on proxy: trap result did not include a key of the non-extensible target");
        --remaining;
    }
    if (remaining !== 0) type_error("'ownKeys' on proxy: trap returned extra keys but the proxy target is non-extensible");
    return keys;
}

function proxyListed(seen: any, seenSymbols: unknown[], key: unknown): boolean {
    return typeof key === "string" ? key in seen : proxyIndexOf(seenSymbols, key) >= 0;
}

function proxyIndexOf(list: unknown[], key: unknown): number {
    for (let index = 0; index < list.length; ++index) if (list[index] === key) return index;
    return -1;
}

// ToLength(argument) (7.1.20).
function objToLength(argument: unknown): number {
    const number = objIsObject(argument) ? Number(objToPrimitive(argument, "number")) : Number(argument);
    if (!(number > 0)) return 0;
    if (number === Infinity) return 9007199254740991;
    const integer = number - (number % 1);
    return integer > 9007199254740991 ? 9007199254740991 : integer;
}

// [[Call]](thisArgument, argumentsList) (10.5.12), the arguments as an array.
export function proxyCall(proxy: unknown, self: unknown, list: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "apply");
    if (trap === undefined) return Reflect.apply(target, self, list);
    return invokeCallback(handler, trap, target, self, list);
}

// [[Construct]](argumentsList, newTarget) (10.5.13), the arguments as an array.
export function proxyConstruct(proxy: unknown, list: unknown, newTarget: unknown): unknown {
    const handler = proxyHandlerOf(proxy), target = proxy_target(proxy);
    const trap = proxyTrap(handler, "construct");
    if (trap === undefined) return Reflect.construct(target, list, newTarget);
    const result = invokeCallback(handler, trap, target, list, newTarget);
    if (!objIsObject(result)) type_error("'construct' on proxy: trap returned a value that is not an object");
    return result;
}

// CreateListFromArrayLike(obj) (ECMA-262 7.3.19) once length is known, running index getters and
// Proxy traps in forward order without restarting the call window O(N^2) times.
function createListWithLength(list: unknown, length: number): unknown[] {
    const args: unknown[] = [];
    for (let i = 0; i < length; i += 1) defineResult(args, i, objGet(list, `${i}`, list));
    return args;
}

// Reflect.construct(target, list, newTarget) whose list is a Proxy, or reached through a value
// (Function.prototype.call or apply) with a Proxy new target (native.c, ta_call_window).
export function proxyReflectConstruct(target: unknown, list: unknown, newTarget: unknown): unknown {
    const length = objToLength(objGet(list, "length", list));
    return Reflect.construct(target as any, createListWithLength(list, length), newTarget as any);
}

// Reflect.construct(target, list, newTarget) whose length was already read and whose elements hit
// an index getter (native.c, ta_call_window).
export function proxyConstructArrayLike(target: unknown, list: unknown, newTarget: unknown, length: unknown): unknown {
    return Reflect.construct(target as any, createListWithLength(list, length as number), newTarget as any);
}

// Function.prototype.apply / Reflect.apply whose list is a Proxy (native.c, ta_call_window).
export function proxyReflectApply(target: unknown, self: unknown, list: unknown): unknown {
    const length = objToLength(objGet(list, "length", list));
    return Reflect.apply(target as any, self, createListWithLength(list, length));
}

// Function.prototype.apply / Reflect.apply whose length was already read and whose elements hit
// an index getter (native.c, ta_call_window).
export function proxyApplyArrayLike(target: unknown, self: unknown, list: unknown, length: unknown): unknown {
    return Reflect.apply(target as any, self, createListWithLength(list, length as number));
}

// A base constructor's this, OrdinaryCreateFromConstructor(newTarget, "%Object.prototype%"), when
// newTarget is a Proxy whose get trap reads its prototype (builtin-function.c, ta_construct_receiver):
// what the Object constructor makes for a new target other than itself (20.1.1.1 step 1).
export function proxyReceiver(newTarget: unknown): unknown {
    const prototype = objGet(newTarget, "prototype", newTarget); // GetPrototypeFromConstructor (10.1.14).
    if (typeof prototype !== "function" && (typeof prototype !== "object" || prototype === null)) {
        p6r_function_realm(newTarget); // GetFunctionRealm: a revoked Proxy is a TypeError.
        return {};
    }
    return invokeCallback(undefined, arr_native("Object.create"), prototype);
}

// CreateDynamicFunction's GetPrototypeFromConstructor (20.2.1.1.1) after the parse, when newTarget
// is a Proxy whose get trap reads its prototype (linked.c): fallback is the constructor's prototype
// in newTarget's realm.
export function proxyDynamicPrototype(made: unknown, newTarget: unknown, fallback: unknown): unknown {
    const prototype = objGet(newTarget, "prototype", newTarget);
    if (!objIsObject(prototype)) p6r_function_realm(newTarget); // GetFunctionRealm: a revoked Proxy is a TypeError.
    objSetPrototypeOf(made, objIsObject(prototype) ? prototype : fallback);
    return made;
}

// The property operations of guest code on a Proxy: its key converted first (ToPropertyKey).

export function proxyGetValue(proxy: unknown, key: unknown, receiver: unknown): unknown {
    return proxyGet(proxy, objToKey(key), receiver);
}

// An assignment: a false answer is a TypeError in strict code, and the value is its result.
export function proxyAssign(proxy: unknown, key: unknown, value: unknown, receiver: unknown): unknown {
    if (!proxySet(proxy, objToKey(key), value, receiver)) type_error("'set' on proxy: trap returned falsish");
    return value;
}

function proxySetValue(proxy: unknown, key: unknown, value: unknown, receiver: unknown): unknown {
    return proxySet(proxy, objToKey(key), value, receiver);
}

export function proxyHasKey(proxy: unknown, key: unknown): unknown {
    return proxyHas(proxy, objToKey(key));
}

// The delete operator: a false answer is a TypeError in strict code.
export function proxyDeleteKey(proxy: unknown, key: unknown): unknown {
    if (!proxyDelete(proxy, objToKey(key))) type_error("'deleteProperty' on proxy: trap returned falsish");
    return true;
}
