// node:util for the suites harness: format, inspect, promisify and the type predicates, pure.
// inspect writes Node.js's shape for plain data; it does not reproduce every option.

function quoted(text) {
    return `'${text.replaceAll("\\", "\\\\").replaceAll("'", "\\'").replaceAll("\n", "\\n")}'`;
}

function key(name) {
    return /^[A-Za-z_$][A-Za-z0-9_$]*$/.test(name) ? name : quoted(name);
}

function show(value, depth, seen, top) {
    switch (typeof value) {
    case "string": return top ? value : quoted(value);
    case "number": return Object.is(value, -0) ? "-0" : String(value);
    case "bigint": return `${value}n`;
    case "symbol": return value.toString();
    case "undefined": return "undefined";
    case "function": return value.name ? `[Function: ${value.name}]` : "[Function (anonymous)]";
    default: break;
    }
    if (value === null) return "null";
    if (seen.includes(value)) return "[Circular *1]";
    if (value instanceof Error) return value.stack ?? `${value.name}: ${value.message}`;
    if (value instanceof Date) return value.toISOString();
    if (value instanceof RegExp) return String(value);
    if (depth > 2) return Array.isArray(value) ? "[Array]" : "[Object]";
    const inner = [...seen, value];
    if (Array.isArray(value)) {
        if (value.length === 0) return "[]";
        return `[ ${value.map((item) => show(item, depth + 1, inner, false)).join(", ")} ]`;
    }
    if (value instanceof Map) {
        const parts = [];
        for (const [name, item] of value) parts.push(`${show(name, depth + 1, inner, false)} => ${show(item, depth + 1, inner, false)}`);
        return `Map(${value.size}) {${parts.length ? ` ${parts.join(", ")} ` : ""}}`;
    }
    if (value instanceof Set) {
        const parts = [];
        for (const item of value) parts.push(show(item, depth + 1, inner, false));
        return `Set(${value.size}) {${parts.length ? ` ${parts.join(", ")} ` : ""}}`;
    }
    const names = Object.keys(value);
    const prototype = Object.getPrototypeOf(value);
    const label = prototype === null ? "[Object: null prototype] " :
        prototype !== Object.prototype && prototype.constructor && prototype.constructor.name ? `${prototype.constructor.name} ` : "";
    if (names.length === 0) return `${label}{}`;
    return `${label}{ ${names.map((name) => `${key(name)}: ${show(value[name], depth + 1, inner, false)}`).join(", ")} }`;
}

export function inspect(value) {
    return show(value, 0, [], false);
}

export function format(first, ...args) {
    if (typeof first !== "string") return [first, ...args].map((item) => show(item, 0, [], true)).join(" ");
    let text = "";
    let next = 0;
    for (let index = 0; index < first.length; index++) {
        const character = first.charAt(index);
        if (character !== "%" || index + 1 >= first.length) { text += character; continue; }
        const directive = first.charAt(index + 1);
        if (directive === "%") { text += "%"; index++; continue; }
        if (!"sdifjoOc".includes(directive) || next >= args.length) { text += character; continue; }
        const value = args[next++];
        index++;
        switch (directive) {
        case "s": text += typeof value === "string" ? value : show(value, 1, [], true); break;
        case "d": case "i": text += String(directive === "i" ? Math.trunc(Number(value)) : Number(value)); break;
        case "f": text += String(Number(value)); break;
        case "j": text += JSON.stringify(value); break;
        case "c": break;
        default: text += show(value, 0, [], false);
        }
    }
    for (; next < args.length; next++) text += ` ${show(args[next], 0, [], true)}`;
    return text;
}

export function promisify(original) {
    return (...args) => new Promise((resolve, reject) => {
        original(...args, (error, value) => error ? reject(error) : resolve(value));
    });
}

export function callbackify(original) {
    return (...args) => {
        const callback = args.pop();
        original(...args).then((value) => callback(null, value), (error) => callback(error));
    };
}

export function deprecate(fn) {
    return fn;
}

export function inherits(constructor, parent) {
    Object.setPrototypeOf(constructor.prototype, parent.prototype);
    Object.setPrototypeOf(constructor, parent);
}

export function isDeepStrictEqual(a, b) {
    if (Object.is(a, b)) return true;
    if (typeof a !== "object" || typeof b !== "object" || a === null || b === null) return false;
    if (Object.getPrototypeOf(a) !== Object.getPrototypeOf(b)) return false;
    const names = Object.keys(a);
    if (names.length !== Object.keys(b).length) return false;
    return names.every((name) => Object.hasOwn(b, name) && isDeepStrictEqual(a[name], b[name]));
}

export const types = {
    isPromise: (value) => value instanceof Promise,
    isDate: (value) => value instanceof Date,
    isRegExp: (value) => value instanceof RegExp,
    isMap: (value) => value instanceof Map,
    isSet: (value) => value instanceof Set,
    isNativeError: (value) => value instanceof Error,
    isUint8Array: (value) => value instanceof Uint8Array,
    isAsyncFunction: (value) => typeof value === "function" && value.constructor && value.constructor.name === "AsyncFunction",
};

export const TextEncoder = globalThis.TextEncoder;
export const TextDecoder = globalThis.TextDecoder;

export default {inspect, format, promisify, callbackify, deprecate, inherits, isDeepStrictEqual, types, TextEncoder,
    TextDecoder};
