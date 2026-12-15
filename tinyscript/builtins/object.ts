// The internal methods of any object (ECMA-262 10.1, 10.4, 10.5) and the Object and Reflect
// functions built on them. A Proxy's run its traps (builtins/proxy.ts); any other object's run as
// C through ordinary_operation, which never meets a Proxy and calls no guest code. A getter, a
// setter or a trap runs as a call of this frame, so it may call back into a built-in, yield its
// fuel or wait for its host.
//
// A property descriptor is held as an object with no prototype and only the fields it has, so a
// field another object inherits is never read as one of its own (ordinary_operation makes the
// descriptors it answers so; objFromDescriptor makes the object a program sees).
//
// ordinary_operation's operations (src/builtin.h, ta_ordinary_operation): 0 [[GetOwnProperty]],
// 1 [[DefineOwnProperty]], 2 [[OwnPropertyKeys]], 3 [[GetPrototypeOf]], 4 [[SetPrototypeOf]],
// 5 [[IsExtensible]], 6 [[PreventExtensions]], 7 [[Delete]], 8 a get, 9 a has, 10 a fixed own
// property, 11 a typed array's numeric key, 12 [[Set]], 13 Object.prototype.toString's builtin tag,
// 14 a private element added to a Proxy (the one operation that takes a Proxy).

function objIsObject(value: unknown): boolean {
    return (typeof value === "object" && value !== null) || typeof value === "function";
}

function objIsProxy(value: unknown): boolean {
    return proxy_handler(value) !== undefined;
}

// SameValue(x, y) (7.2.9).
function objSameValue(x: unknown, y: unknown): boolean {
    if (typeof x === "number" && typeof y === "number") {
        if (x !== x) return y !== y;
        if (x === 0 && y === 0) return 1 / x === 1 / y;
    }
    return x === y;
}

// An object with no prototype, to hold a descriptor or a list of keys seen.
function objRecord(): any {
    const record = {};
    ordinary_operation(4, record, null, undefined);
    return record;
}

// ToPropertyKey(argument) (7.1.19): ToPrimitive with hint string, then a symbol or ToString.
function objToKey(argument: unknown): unknown {
    if (typeof argument === "string" || typeof argument === "symbol") return argument;
    let key: unknown = argument;
    if (objIsObject(argument)) key = objToPrimitive(argument, "string");
    if (typeof key === "symbol") return key;
    return String(key);
}

// ToPrimitive(input, hint) (7.1.1) of an object: @@toPrimitive, else OrdinaryToPrimitive.
function objToPrimitive(input: unknown, hint: unknown): unknown {
    const exotic = (input as any)[Symbol.toPrimitive];
    if (exotic !== undefined && exotic !== null) {
        requireCallable(exotic);
        const result = invokeCallback(input, exotic, hint);
        if (objIsObject(result)) type_error("Cannot convert object to primitive value");
        return result;
    }
    return objOrdinaryToPrimitive(input, hint);
}

// OrdinaryToPrimitive(O, hint) (7.1.1.1): toString first for the string hint, else valueOf first.
function objOrdinaryToPrimitive(input: unknown, hint: unknown): unknown {
    const first = hint === "string" ? "toString" : "valueOf", second = hint === "string" ? "valueOf" : "toString";
    const method = (input as any)[first];
    if (typeof method === "function") {
        const result = invokeCallback(input, method);
        if (!objIsObject(result)) return result;
    }
    const other = (input as any)[second];
    if (typeof other === "function") {
        const result = invokeCallback(input, other);
        if (!objIsObject(result)) return result;
    }
    type_error("Cannot convert object to primitive value");
    return undefined;
}

// ToPropertyDescriptor(Obj) (6.2.6.5): the fields read in the specification's order, by
// HasProperty and Get, so a Proxy's traps and a getter run.
function objToDescriptor(attributes: unknown): unknown {
    if (!objIsObject(attributes)) type_error("Property description must be an object");
    const descriptor = objRecord();
    if (objHasProperty(attributes, "enumerable")) descriptor.enumerable = !!objGet(attributes, "enumerable", attributes);
    if (objHasProperty(attributes, "configurable")) descriptor.configurable = !!objGet(attributes, "configurable", attributes);
    if (objHasProperty(attributes, "value")) descriptor.value = objGet(attributes, "value", attributes);
    if (objHasProperty(attributes, "writable")) descriptor.writable = !!objGet(attributes, "writable", attributes);
    if (objHasProperty(attributes, "get")) {
        const getter = objGet(attributes, "get", attributes);
        if (getter !== undefined && typeof getter !== "function") type_error("Getter must be a function");
        descriptor.get = getter;
    }
    if (objHasProperty(attributes, "set")) {
        const setter = objGet(attributes, "set", attributes);
        if (setter !== undefined && typeof setter !== "function") type_error("Setter must be a function");
        descriptor.set = setter;
    }
    if (("get" in descriptor || "set" in descriptor) && ("value" in descriptor || "writable" in descriptor))
        type_error("Invalid property descriptor. Cannot both specify accessors and a value or writable attribute");
    return descriptor;
}

// FromPropertyDescriptor(Desc) (6.2.6.4): an ordinary object with Desc's fields, or undefined.
function objFromDescriptor(descriptor: any): unknown {
    if (descriptor === undefined) return undefined;
    const result = {};
    if ("value" in descriptor) objCreateDataProperty(result, "value", descriptor.value);
    if ("writable" in descriptor) objCreateDataProperty(result, "writable", descriptor.writable);
    if ("get" in descriptor) objCreateDataProperty(result, "get", descriptor.get);
    if ("set" in descriptor) objCreateDataProperty(result, "set", descriptor.set);
    if ("enumerable" in descriptor) objCreateDataProperty(result, "enumerable", descriptor.enumerable);
    if ("configurable" in descriptor) objCreateDataProperty(result, "configurable", descriptor.configurable);
    return result;
}

// A descriptor as ordinary_operation's [[DefineOwnProperty]] reads it: its fields its own data.
function objDescriptorObject(descriptor: any): unknown {
    const result = objRecord();
    if ("value" in descriptor) result.value = descriptor.value;
    if ("writable" in descriptor) result.writable = descriptor.writable;
    if ("get" in descriptor) result.get = descriptor.get;
    if ("set" in descriptor) result.set = descriptor.set;
    if ("enumerable" in descriptor) result.enumerable = descriptor.enumerable;
    if ("configurable" in descriptor) result.configurable = descriptor.configurable;
    return result;
}

function objIsAccessorDescriptor(descriptor: any): boolean {
    return descriptor !== undefined && ("get" in descriptor || "set" in descriptor);
}

function objIsDataDescriptor(descriptor: any): boolean {
    return descriptor !== undefined && ("value" in descriptor || "writable" in descriptor);
}

// CreateDataProperty(O, P, V) (7.3.5).
function objCreateDataProperty(target: unknown, key: unknown, value: unknown): boolean {
    const descriptor = objRecord();
    descriptor.value = value;
    descriptor.writable = true;
    descriptor.enumerable = true;
    descriptor.configurable = true;
    return objDefineOwnProperty(target, key, descriptor);
}

// The internal methods, dispatched on a Proxy.

function objGetPrototypeOf(target: unknown): unknown {
    return objIsProxy(target) ? proxyGetPrototypeOf(target) : ordinary_operation(3, target, undefined, undefined);
}

function objSetPrototypeOf(target: unknown, prototype: unknown): unknown {
    return objIsProxy(target) ? proxySetPrototypeOf(target, prototype) : !!ordinary_operation(4, target, prototype, undefined);
}

function objIsExtensible(target: unknown): unknown {
    return objIsProxy(target) ? proxyIsExtensible(target) : !!ordinary_operation(5, target, undefined, undefined);
}

function objPreventExtensions(target: unknown): unknown {
    return objIsProxy(target) ? proxyPreventExtensions(target) : !!ordinary_operation(6, target, undefined, undefined);
}

// target.[[GetOwnProperty]](P) for a Proxy's invariant check, which reads only a property that is
// not configurable, or with extensible, one of a target that is not extensible: an ordinary target
// answers undefined in C for any other, unobservably.
function objFixedOwn(target: unknown, key: unknown, extensible: boolean): any {
    if (objIsProxy(target)) return proxyGetOwnProperty(target, key);
    if (extensible && !ordinary_operation(5, target, undefined, undefined)) return ordinary_operation(0, target, key, undefined);
    return ordinary_operation(10, target, key, undefined);
}

// [[GetOwnProperty]](P): a descriptor with no prototype, or undefined.
function objGetOwnProperty(target: unknown, key: unknown): unknown {
    return objIsProxy(target) ? proxyGetOwnProperty(target, key) : ordinary_operation(0, target, key, undefined);
}

// [[DefineOwnProperty]](P, Desc), Desc a descriptor with no prototype.
function objDefineOwnProperty(target: unknown, key: unknown, descriptor: unknown): unknown {
    if (objIsProxy(target)) return proxyDefineOwnProperty(target, key, descriptor);
    const fields = descriptor as any;
    if (key === "length" && Array.isArray(target) && "value" in fields && objIsObject(fields.value)) {
        // ArraySetLength (10.4.2.4) converts the value twice, which calls its valueOf twice.
        const newLen = +fields.value >>> 0, numberLen = +fields.value;
        if (newLen !== numberLen) throw new RangeError("Invalid array length");
        const converted = objRecord();
        const names = ["enumerable", "configurable", "writable", "get", "set"];
        for (let index = 0; index < names.length; ++index)
            if (names[index] in fields) converted[names[index]] = fields[names[index]];
        converted.value = newLen;
        return !!ordinary_operation(1, target, key, objDescriptorObject(converted));
    }
    return !!ordinary_operation(1, target, key, objDescriptorObject(descriptor));
}

function objOwnKeys(target: unknown): unknown {
    return objIsProxy(target) ? proxyOwnKeys(target) : ordinary_operation(2, target, undefined, undefined);
}

function objDelete(target: unknown, key: unknown): unknown {
    return objIsProxy(target) ? proxyDelete(target, key) : !!ordinary_operation(7, target, key, undefined);
}

// [[HasProperty]](P): OrdinaryHasProperty (10.1.7.1) down the chain to a Proxy's.
function objHasProperty(target: unknown, key: unknown): unknown {
    let object: unknown = target;
    if (!objIsProxy(object)) {
        const found = ordinary_operation(9, object, key, undefined);
        if (found !== object) return found;
    }
    for (;;) {
        if (objIsProxy(object)) return proxyHas(object, key);
        if (ordinary_operation(0, object, key, undefined) !== undefined) return true;
        if (ordinary_operation(11, object, key, undefined)) return false; // A typed array's index it does not hold.
        object = ordinary_operation(3, object, undefined, undefined);
        if (object === null) return false;
    }
    return false;
}

// [[Get]](P, Receiver): OrdinaryGet (10.1.8.1) down the chain to a Proxy's.
function objGet(target: unknown, key: unknown, receiver: unknown): unknown {
    let object: unknown = target;
    if (!objIsProxy(object)) { // Without a getter or a Proxy, the read in C; its value is the same for any receiver.
        const found = ordinary_operation(8, object, key, receiver);
        if (found !== object) return found;
    }
    for (;;) {
        if (objIsProxy(object)) return proxyGet(object, key, receiver);
        const descriptor = ordinary_operation(0, object, key, undefined);
        if (descriptor !== undefined) {
            if (!("get" in descriptor)) return descriptor.value;
            const getter = descriptor.get;
            return getter === undefined ? undefined : invokeCallback(receiver, getter);
        }
        if (ordinary_operation(11, object, key, undefined)) return undefined;
        object = ordinary_operation(3, object, undefined, undefined);
        if (object === null) return undefined;
    }
    return undefined;
}

// [[Set]](P, V, Receiver): OrdinarySet (10.1.9.1) down the chain to a Proxy's.
function objSet(target: unknown, key: unknown, value: unknown, receiver: unknown): unknown {
    let object: unknown = target, owned: any = undefined;
    for (;;) {
        if (objIsProxy(object)) return proxySet(object, key, value, receiver);
        if (ordinary_operation(11, object, key, undefined)) { // TypedArray [[Set]] (10.4.5.5).
            if (object === receiver) return ordinary_operation(12, object, key, value);
            if (ordinary_operation(0, object, key, undefined) === undefined) return true;
        }
        owned = ordinary_operation(0, object, key, undefined);

        if (owned !== undefined) break;
        object = ordinary_operation(3, object, undefined, undefined);
        if (object === null) break;
    }
    return objSetWithOwnDescriptor(key, value, receiver, owned);
}

// OrdinarySetWithOwnDescriptor (10.1.9.2), from step 2, ownDesc found down the chain (or undefined).
function objSetWithOwnDescriptor(key: unknown, value: unknown, receiver: unknown, owned: any): boolean {
    if (owned === undefined || !("get" in owned || "set" in owned)) {
        if (owned !== undefined && !owned.writable) return false;
        if (!objIsObject(receiver)) return false;
        const existing = objGetOwnProperty(receiver, key);
        if (existing !== undefined) {
            if (objIsAccessorDescriptor(existing) || !existing.writable) return false;
            const change = objRecord();
            change.value = value;
            return objDefineOwnProperty(receiver, key, change);
        }
        return objCreateDataProperty(receiver, key, value);
    }
    const setter = owned.set;
    if (setter === undefined) return false;
    invokeCallback(receiver, setter, value);
    return true;
}

// ToObject(argument) (7.1.18).
function objToObject(argument: unknown): unknown {
    if (argument === undefined || argument === null) type_error("Cannot convert undefined or null to object");
    return objIsObject(argument) ? argument : Object(argument);
}

function objRequireObject(target: unknown, method: unknown): void {
    if (!objIsObject(target)) type_error(method + " called on non-object");
}

// EnumerableOwnProperties(O, kind) (7.3.23): 0 keys, 1 values, 2 entries.
function objEnumerableOwn(object: unknown, kind: number): unknown {
    const keys = objOwnKeys(object), result: unknown[] = [];
    for (let index = 0; index < keys.length; ++index) {
        const key = keys[index];
        if (typeof key !== "string") continue;
        const descriptor = objGetOwnProperty(object, key);
        if (descriptor === undefined || !descriptor.enumerable) continue;
        if (kind === 0) defineResult(result, result.length, key);
        else {
            const value = objGet(object, key, object);
            defineResult(result, result.length, kind === 1 ? value : [key, value]);
        }
    }
    return result;
}

// [[OwnPropertyKeys]] of one type: strings (names) or symbols.
function objOwnKeysOf(object: unknown, symbols: boolean): unknown {
    const keys = objOwnKeys(object), result: unknown[] = [];
    for (let index = 0; index < keys.length; ++index)
        if ((typeof keys[index] === "symbol") === symbols) defineResult(result, result.length, keys[index]);
    return result;
}

export function objKeys(object: unknown): unknown {
    return objEnumerableOwn(objToObject(object), 0);
}

export function objValues(object: unknown): unknown {
    return objEnumerableOwn(objToObject(object), 1);
}

export function objEntries(object: unknown): unknown {
    return objEnumerableOwn(objToObject(object), 2);
}

export function objGetOwnPropertyNames(object: unknown): unknown {
    return objOwnKeysOf(objToObject(object), false);
}

export function objGetOwnPropertySymbols(object: unknown): unknown {
    return objOwnKeysOf(objToObject(object), true);
}

export function objGetOwnPropertyDescriptor(object: unknown, key: unknown): unknown {
    const target = objToObject(object);
    return objFromDescriptor(objGetOwnProperty(target, objToKey(key)));
}

export function objGetOwnPropertyDescriptors(object: unknown): unknown {
    const target = objToObject(object), keys = objOwnKeys(target), result = {};
    for (let index = 0; index < keys.length; ++index) {
        const descriptor = objFromDescriptor(objGetOwnProperty(target, keys[index]));
        if (descriptor !== undefined) objCreateDataProperty(result, keys[index], descriptor);
    }
    return result;
}

// DefinePropertyOrThrow(O, P, Desc) (7.3.8).
function objDefineOrThrow(target: unknown, key: unknown, descriptor: unknown): void {
    if (!objDefineOwnProperty(target, key, descriptor)) type_error("Cannot define property " + String(key));
}

export function objDefineProperty(object: unknown, key: unknown, attributes: unknown): unknown {
    objRequireObject(object, "Object.defineProperty");
    const property = objToKey(key);
    objDefineOrThrow(object, property, objToDescriptor(attributes));
    return object;
}

// ObjectDefineProperties(O, Properties) (20.1.2.3.1).
export function objDefineProperties(object: unknown, properties: unknown): unknown {
    objRequireObject(object, "Object.defineProperties");
    const props = objToObject(properties), keys = objOwnKeys(props);
    const names: unknown[] = [], descriptors: unknown[] = [];
    for (let index = 0; index < keys.length; ++index) {
        const own = objGetOwnProperty(props, keys[index]);
        if (own === undefined || !own.enumerable) continue;
        defineResult(names, names.length, keys[index]);
        defineResult(descriptors, descriptors.length, objToDescriptor(objGet(props, keys[index], props)));
    }
    for (let index = 0; index < names.length; ++index) objDefineOrThrow(object, names[index], descriptors[index]);
    return object;
}

// Object.assign(target, ...sources), the sources as an array.
export function objAssign(target: unknown, sources: unknown): unknown {
    const to = objToObject(target), list = sources as unknown[];
    for (let source = 0; source < list.length; ++source) {
        if (list[source] === undefined || list[source] === null) continue;
        const from = objToObject(list[source]), keys = objOwnKeys(from);
        for (let index = 0; index < keys.length; ++index) {
            const descriptor = objGetOwnProperty(from, keys[index]);
            if (descriptor === undefined || !descriptor.enumerable) continue;
            const value = objGet(from, keys[index], from);
            if (!objSet(to, keys[index], value, to)) type_error("Cannot assign to read only property " + String(keys[index]));
        }
    }
    return to;
}

// CopyDataProperties(target, source, excludedItems) (7.3.25): an object spread or rest whose source
// is a Proxy, holds a getter or is a module namespace. excluded is an array of keys, or undefined.
export function objCopy(target: unknown, source: unknown, excluded: unknown): unknown {
    if (source === undefined || source === null) return target;
    const from = objToObject(source), keys = objOwnKeys(from) as unknown[];
    for (let index = 0; index < keys.length; ++index) {
        const key = keys[index];
        if (excluded !== undefined && proxyIndexOf(excluded as unknown[], key) >= 0) continue;
        const descriptor = objGetOwnProperty(from, key) as any;
        if (descriptor === undefined || !descriptor.enumerable) continue;
        objCreateDataProperty(target, key, objGet(from, key, from));
    }
    return target;
}

// A descriptor log's rows from row on, defined on its target, log[0], by DefinePropertyOrThrow:
// Object.defineProperties and a class field's definition whose target is a Proxy, or an array's
// length given an object. A row is the key, the mask of the fields present, then the fields in the
// order enumerable, configurable, value, writable, get, set (TA_DESC_*).
export function objCommitDescriptors(log: unknown, row: unknown): unknown {
    const rows = log as unknown[], target = rows[0];
    const names = ["enumerable", "configurable", "value", "writable", "get", "set"];
    for (let at = row as number; at < rows.length; at += names.length + 2) {
        const descriptor = objRecord(), mask = rows[at + 1] as number;
        for (let field = 0; field < names.length; ++field)
            if ((mask >> field) & 1) descriptor[names[field]] = rows[at + 2 + field];
        objDefineOrThrow(target, rows[at], descriptor);
    }
    return undefined;
}

// PrivateFieldAdd, or PrivateMethodOrAccessorAdd of a class's brand, on a Proxy (7.3.31, 7.3.32,
// with proposal-nonextensible-applies-to-private): ? IsExtensible(O) first, which runs its
// isExtensible trap, then the element, which no trap sees (src/property.c, ta_private_define).
export function objPrivateAdd(proxy: unknown, name: unknown, value: unknown): unknown {
    if (!objIsExtensible(proxy)) type_error("Cannot add a private element to a non-extensible object");
    return ordinary_operation(14, proxy, name, value);
}

export function objCreate(prototype: unknown, properties: unknown): unknown {
    if (prototype !== null && !objIsObject(prototype)) type_error("Object prototype may only be an Object or null");
    const object = {};
    ordinary_operation(4, object, prototype, undefined);
    if (properties !== undefined) objDefineProperties(object, properties);
    return object;
}

// SetIntegrityLevel(O, level) (7.3.15): frozen or sealed.
function objSetIntegrity(object: unknown, frozen: boolean): boolean {
    if (!objPreventExtensions(object)) return false;
    const keys = objOwnKeys(object);
    for (let index = 0; index < keys.length; ++index) {
        const descriptor = objRecord();
        descriptor.configurable = false;
        if (frozen) {
            const current = objGetOwnProperty(object, keys[index]);
            if (current === undefined) continue;
            if (!objIsAccessorDescriptor(current)) descriptor.writable = false;
        }
        objDefineOrThrow(object, keys[index], descriptor);
    }
    return true;
}

// TestIntegrityLevel(O, level) (7.3.16).
function objTestIntegrity(object: unknown, frozen: boolean): boolean {
    if (objIsExtensible(object)) return false;
    const keys = objOwnKeys(object);
    for (let index = 0; index < keys.length; ++index) {
        const current = objGetOwnProperty(object, keys[index]);
        if (current === undefined) continue;
        if (current.configurable) return false;
        if (frozen && objIsDataDescriptor(current) && current.writable) return false;
    }
    return true;
}

export function objFreeze(object: unknown): unknown {
    if (objIsObject(object) && !objSetIntegrity(object, true)) type_error("Cannot freeze");
    return object;
}

export function objSeal(object: unknown): unknown {
    if (objIsObject(object) && !objSetIntegrity(object, false)) type_error("Cannot seal");
    return object;
}

export function objIsFrozen(object: unknown): unknown {
    return !objIsObject(object) || objTestIntegrity(object, true);
}

export function objIsSealed(object: unknown): unknown {
    return !objIsObject(object) || objTestIntegrity(object, false);
}

export function objObjectIsExtensible(object: unknown): unknown {
    return objIsObject(object) && objIsExtensible(object);
}

export function objObjectPreventExtensions(object: unknown): unknown {
    if (objIsObject(object) && !objPreventExtensions(object)) type_error("Cannot prevent extensions");
    return object;
}

export function objObjectGetPrototypeOf(object: unknown): unknown {
    return objGetPrototypeOf(objToObject(object));
}

export function objObjectSetPrototypeOf(object: unknown, prototype: unknown): unknown {
    if (object === undefined || object === null) type_error("Object.setPrototypeOf called on null or undefined");
    if (prototype !== null && !objIsObject(prototype)) type_error("Object prototype may only be an Object or null");
    if (!objIsObject(object)) return object;
    if (!objSetPrototypeOf(object, prototype)) type_error("Cannot set the prototype");
    return object;
}

export function objHasOwn(object: unknown, key: unknown): unknown {
    const target = objToObject(object);
    return objGetOwnProperty(target, objToKey(key)) !== undefined;
}

export function objHasOwnProperty(self: unknown, key: unknown): unknown {
    const property = objToKey(key);
    return objGetOwnProperty(objToObject(self), property) !== undefined;
}

export function objPropertyIsEnumerable(self: unknown, key: unknown): unknown {
    const property = objToKey(key);
    const descriptor = objGetOwnProperty(objToObject(self), property);
    return descriptor !== undefined && !!descriptor.enumerable;
}

export function objIsPrototypeOf(self: unknown, value: unknown): unknown {
    if (!objIsObject(value)) return false;
    const object = objToObject(self);
    let current: unknown = value;
    for (;;) {
        current = objGetPrototypeOf(current);
        if (current === null) return false;
        if (current === object) return true;
    }
    return false;
}

// Object.prototype.__lookupGetter__ and __lookupSetter__ (B.2.2.4, B.2.2.5).
function objLookupAccessor(self: unknown, key: unknown, setter: boolean): unknown {
    let object = objToObject(self);
    const property = objToKey(key);
    for (;;) {
        const descriptor = objGetOwnProperty(object, property);
        if (descriptor !== undefined) {
            if (!objIsAccessorDescriptor(descriptor)) return undefined;
            return setter ? descriptor.set : descriptor.get;
        }
        object = objGetPrototypeOf(object);
        if (object === null) return undefined;
    }
    return undefined;
}

export function objLookupGetter(self: unknown, key: unknown): unknown {
    return objLookupAccessor(self, key, false);
}

export function objLookupSetter(self: unknown, key: unknown): unknown {
    return objLookupAccessor(self, key, true);
}

// Object.prototype.__defineGetter__ and __defineSetter__ (B.2.2.2, B.2.2.3).
function objDefineAccessor(self: unknown, key: unknown, accessor: unknown, setter: boolean): unknown {
    const object = objToObject(self);
    if (typeof accessor !== "function") type_error("Object.prototype.__defineGetter__: Expecting function");
    const descriptor = objRecord();
    if (setter) descriptor.set = accessor;
    else descriptor.get = accessor;
    descriptor.enumerable = true;
    descriptor.configurable = true;
    objDefineOrThrow(object, objToKey(key), descriptor);
    return undefined;
}

export function objDefineGetter(self: unknown, key: unknown, getter: unknown): unknown {
    return objDefineAccessor(self, key, getter, false);
}

export function objDefineSetter(self: unknown, key: unknown, setter: unknown): unknown {
    return objDefineAccessor(self, key, setter, true);
}

// get and set Object.prototype.__proto__ (B.2.2.1).
export function objProtoGet(self: unknown): unknown {
    return objGetPrototypeOf(objToObject(self));
}

export function objProtoSet(self: unknown, prototype: unknown): unknown {
    if (self === undefined || self === null) type_error("Object.prototype.__proto__ called on null or undefined");
    if (prototype !== null && !objIsObject(prototype)) return undefined;
    if (!objIsObject(self)) return undefined;
    if (!objSetPrototypeOf(self, prototype)) type_error("Cannot set the prototype");
    return undefined;
}

// Object.prototype.toString (20.1.3.6) whose @@toStringTag read meets a Proxy: of a Proxy, whose
// builtin tag has no internal slot but IsArray's and [[Call]], or of an object that inherits from one.
export function objToString(self: unknown): unknown {
    if (self === undefined) return "[object Undefined]";
    if (self === null) return "[object Null]";
    const object = objToObject(self);
    const builtin = objIsProxy(object) ? (Array.isArray(object) ? "Array" : typeof object === "function" ? "Function" : "Object") :
        ordinary_operation(13, object, undefined, undefined);
    const tag = objGet(object, Symbol.toStringTag, object);
    return "[object " + (typeof tag === "string" ? tag : builtin) + "]";
}

// Error.prototype.toString (20.5.3.4) of a Proxy, its name and message read by its traps.
export function objErrorToString(self: unknown): unknown {
    if (!objIsObject(self)) type_error("Error.prototype.toString requires an object receiver");
    const name = (self as any).name, message = (self as any).message;
    const title = name === undefined ? "Error" : `${name}`, text = message === undefined ? "" : `${message}`;
    if (title === "") return text;
    return text === "" ? title : `${title}: ${text}`;
}

// OrdinaryHasInstance(C, O) (7.3.22) whose walk meets a Proxy.
export function objHasInstance(constructor: unknown, value: unknown): unknown {
    if (typeof constructor !== "function") return false;
    if (!objIsObject(value)) return false;
    const prototype = objGet(constructor, "prototype", constructor);
    if (!objIsObject(prototype)) type_error("Function has non-object prototype in instanceof check");
    let current: unknown = value;
    for (;;) {
        current = objGetPrototypeOf(current);
        if (current === null) return false;
        if (current === prototype) return true;
    }
    return false;
}

// SetterThatIgnoresPrototypeProperties(this, home, p, v) (Error.prototype.stack's setter), home
// already refused by the caller.
export function objSetIgnoringPrototype(self: unknown, key: unknown, value: unknown): unknown {
    if (!objIsObject(self)) type_error("Setter called on non-object");
    if (objGetOwnProperty(self, key) === undefined) {
        if (!objCreateDataProperty(self, key, value)) type_error("Cannot define property " + String(key));
    } else if (!objSet(self, key, value, self)) type_error("Cannot assign to read only property " + String(key));
    return undefined;
}

// Reflect (28.1).
export function objReflectDefineProperty(target: unknown, key: unknown, attributes: unknown): unknown {
    objRequireObject(target, "Reflect.defineProperty");
    const property = objToKey(key);
    return objDefineOwnProperty(target, property, objToDescriptor(attributes));
}

export function objReflectDeleteProperty(target: unknown, key: unknown): unknown {
    objRequireObject(target, "Reflect.deleteProperty");
    return objDelete(target, objToKey(key));
}

export function objReflectGet(target: unknown, key: unknown, receiver: unknown, count: number): unknown {
    objRequireObject(target, "Reflect.get");
    return objGet(target, objToKey(key), count < 3 ? target : receiver);
}

export function objReflectGetOwnPropertyDescriptor(target: unknown, key: unknown): unknown {
    objRequireObject(target, "Reflect.getOwnPropertyDescriptor");
    return objFromDescriptor(objGetOwnProperty(target, objToKey(key)));
}

export function objReflectGetPrototypeOf(target: unknown): unknown {
    objRequireObject(target, "Reflect.getPrototypeOf");
    return objGetPrototypeOf(target);
}

export function objReflectHas(target: unknown, key: unknown): unknown {
    objRequireObject(target, "Reflect.has");
    return objHasProperty(target, objToKey(key));
}

export function objReflectIsExtensible(target: unknown): unknown {
    objRequireObject(target, "Reflect.isExtensible");
    return objIsExtensible(target);
}

export function objReflectOwnKeys(target: unknown): unknown {
    objRequireObject(target, "Reflect.ownKeys");
    return objOwnKeys(target);
}

export function objReflectPreventExtensions(target: unknown): unknown {
    objRequireObject(target, "Reflect.preventExtensions");
    return objPreventExtensions(target);
}

export function objReflectSetValue(target: unknown, key: unknown, value: unknown, receiver: unknown, count: number): unknown {
    objRequireObject(target, "Reflect.set");
    return objSet(target, objToKey(key), value, count < 4 ? target : receiver);
}

export function objReflectSetPrototypeOf(target: unknown, prototype: unknown): unknown {
    objRequireObject(target, "Reflect.setPrototypeOf");
    if (prototype !== null && !objIsObject(prototype)) type_error("Object prototype may only be an Object or null");
    return objSetPrototypeOf(target, prototype);
}

// ToPrimitive(input, hint) of a Proxy that a restartable native met (value.c, ta_proxy_primitive):
// its traps run here as guest code, and the replay driver logs the result in the native's journal.
export function p6rToPrimitive(input: unknown, hint: unknown): unknown {
    return objToPrimitive(input, hint);
}

// ToPrimitive(input, hint) for a coercion adapter's argument (the to_primitive intrinsic,
// interpreter.c): hint is a TA_HINT_* (src/internal.h), 1 number, 2 default, 0 and 3 string.
export function p6rCoerce(input: unknown, hint: unknown): unknown {
    return objToPrimitive(input, hint === 1 ? "number" : hint === 2 ? "default" : "string");
}

// Date.prototype[@@toPrimitive](hint) (21.4.4.45) and Date.prototype.toJSON(key) (21.4.4.37) of a this
// value that is a Proxy or inherits from one: generic methods, whose Gets run its traps here.
export function objDateToPrimitive(receiver: unknown, hint: unknown): unknown {
    if (!objIsObject(receiver)) type_error("Date.prototype[Symbol.toPrimitive] called on a non-object");
    if (hint !== "string" && hint !== "default" && hint !== "number") type_error("Invalid hint");
    return objOrdinaryToPrimitive(receiver, hint === "number" ? "number" : "string");
}

export function objDateToJSON(receiver: unknown, key: unknown): unknown {
    const object = receiver as any; // Routed here only for an object (ta_builtin_routes).
    const value = objToPrimitive(object, "number");
    if (typeof value === "number" && (value !== value || value === 1 / 0 || value === -1 / 0)) return null;
    const method = object.toISOString;
    requireCallable(method);
    return invokeCallback(object, method);
}

// ClassDefinitionEvaluation's Get(superclass, "prototype") (15.7.14 step 8.d) when it runs guest code
// (a getter, a Proxy's get trap): read here, then the class linked by p6r_link_class (builtin-function.c),
// which answers the constructor's reference as class_extends does.
export function p6rLinkClass(reference: unknown, parent: unknown): unknown {
    const inherited = (parent as any).prototype;
    if (inherited !== null && !objIsObject(inherited)) type_error("Superclass prototype must be an object or null");
    return p6r_link_class(reference, parent, inherited);
}

// A global identifier a Proxy on the global object's chain answers (builtin-global.c,
// ta_environment_request): HasBinding (9.1.1.2.1) and GetBindingValue's HasProperty and Get
// (9.1.1.2.6), whose traps get the global object as receiver. mode 0 reads (a ReferenceError when
// absent), 1 reads optionally (typeof), 2 answers whether the binding exists; any other mode writes
// value (SetMutableBinding, 9.1.1.2.5, of sloppy code: a refused set is ignored).
export function p6rGlobalBinding(global: unknown, key: unknown, mode: unknown, value: unknown): unknown {
    if (mode !== 0 && mode !== 1 && mode !== 2) return objSet(global, key, value, global);
    if (!objHasProperty(global, key)) {
        if (mode === 0) p6r_reference_error("Identifier is not defined");
        return mode === 2 ? false : undefined;
    }
    if (mode === 2) return true;
    if (!objHasProperty(global, key)) {
        if (mode === 0) p6r_reference_error("Identifier is not defined");
        return undefined;
    }
    return objGet(global, key, global);
}

// Function.prototype.bind (20.2.3.2) of a Proxy (native.c): BoundFunctionCreate's [[GetPrototypeOf]],
// then HasOwnProperty(Target, "length"), Get(Target, "length") and Get(Target, "name"), each by its
// traps; p6r_bind makes the function. list holds the bound this, then the bound arguments.
export function p6rBind(target: unknown, list: unknown): unknown {
    const prototype = objGetPrototypeOf(target);
    const count = (list as unknown[]).length > 0 ? (list as unknown[]).length - 1 : 0;
    let length = 0;
    if (objGetOwnProperty(target, "length") !== undefined) {
        const size = objGet(target, "length", target);
        if (typeof size === "number") {
            const whole = arrInteger(size); // ToIntegerOrInfinity: +Infinity stays, -Infinity is 0 below.
            length = whole > count ? whole - count : 0;
        }
    }
    let name = objGet(target, "name", target);
    if (typeof name !== "string") name = "";
    return p6r_bind(target, prototype, list, [length, name]);
}

// What an Error constructor leaves to the program's code (native.c): InstallErrorCause (20.5.8.1) from
// options whose cause a getter or a Proxy's traps answer (HasProperty, then Get; the cause slot C
// made goes when has answers false), and AggregateError's IteratorToList (7.4.13) of source into
// list, the errors array C made (undefined for every other Error).
export function p6rErrorFinish(source: unknown, error: unknown, options: unknown, list: unknown): unknown {
    if (options !== undefined) {
        if ("cause" in (options as any)) (error as any).cause = (options as any).cause;
        else delete (error as any).cause;
    }
    if (list === undefined) return error;
    const method = (source as any)[arr_symbol(-4) as symbol];
    const iterator = invokeCallback(source, method);
    if (!iterIsObject(iterator)) type_error("Result of the Symbol.iterator method is not an object");
    const next = (iterator as any).next;
    for (let index = 0; ; index++) {
        const step = invokeCallback(iterator, next);
        if (!iterIsObject(step)) type_error("Iterator result is not an object");
        if ((step as any).done) return error;
        defineResult(list, index, (step as any).value);
    }
}
