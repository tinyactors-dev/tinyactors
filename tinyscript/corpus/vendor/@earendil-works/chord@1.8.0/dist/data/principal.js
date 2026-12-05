// Principals: the app's caller identities, and the keys Chord derives from them.
import { chordMetrics } from "../telemetry.js";
import { invalid } from "./errors.js";
/**
 * The key of a principal: its canonical JSON, or `customKey(principal)`. Cached per principal object; a custom key's
 * cache is keyed by the function too, so a live principal never retains a dropped function.
 */
export function principalKey(principal, context, customKey) {
    const cache = customKey === undefined ? defaultKeys : customKeyCache(customKey);
    let key = cache.get(principal);
    if (key === undefined) {
        key = customKey === undefined ? canonicalJson(principal, context) : customKey(principal);
        cache.set(principal, key);
    }
    return key;
}
const defaultKeys = new WeakMap();
/**
 * A principal's own JSON, as the wire carries it (its fields in insertion order): two principals give the same text
 * only when they serialize equally. Cached per principal object, one walk counted per object (decision "References
 * share one wire hold": the caller part of the sharing key).
 */
export function principalJson(principal, context) {
    let json = wireJson.get(principal);
    if (json === undefined) {
        chordMetrics(context.telemetry.metrics).counter("chord.data.walks").add(1);
        json = JSON.stringify(principal);
        wireJson.set(principal, json);
    }
    return json;
}
const wireJson = new WeakMap();
const customKeys = new WeakMap();
function customKeyCache(customKey) {
    let cache = customKeys.get(customKey);
    if (cache === undefined) {
        cache = new WeakMap();
        customKeys.set(customKey, cache);
    }
    return cache;
}
/**
 * Canonical JSON: sorted object keys, `-0` written as `0`. Counts one walk. Built from its parts in one join, so the
 * text is one flat string: keys are kept (a decision's, a reader's arguments), and text concatenated piece by piece
 * is kept as the tree of its pieces (several times its size).
 */
export function canonicalJson(value, context) {
    return canonicalText(value, TAKES_ANY, context);
}
/**
 * `canonicalJson` of a value that must be strict JSON as `isJsonValue` (`json.ts`) has it, refusing in the same walk
 * what is none (`invalid/args`: bytes, a function, `undefined`, a number that is not finite, an object of a class, an
 * array with other properties than its indexes, an accessor, a symbol key, a cycle): a named query's arguments, which
 * plugin code may pass past a schema that checks nothing (readers with equal texts share one read).
 */
export function canonicalJsonOnly(value, context) {
    return canonicalText(value, new StrictJson(), context);
}
const TAKES_ANY = { enter: () => { }, leave: () => { } };
/**
 * The rules of `isJsonValue` (`json.ts`), node by node as the canonical walk reaches each value: each node's own
 * properties are checked, its values when the walk enters them.
 */
class StrictJson {
    /** The objects being written: one entered again is a cycle. */
    #ancestors = new Set();
    enter(value) {
        if (value === null || typeof value === "string" || typeof value === "boolean")
            return;
        if (typeof value === "number") {
            if (!Number.isFinite(value))
                refuse(String(value));
            return;
        }
        if (typeof value !== "object")
            refuse(typeof value === "function" ? "a function" : String(value));
        if (Array.isArray(value)) {
            const keys = Reflect.ownKeys(value);
            // Indexes and `length` only: an extra, a symbol or a missing index changes the count or the kinds.
            if (Object.getPrototypeOf(value) !== Array.prototype)
                refuse("an array of a class");
            if (keys.length !== value.length + 1 || keys.some((key) => typeof key !== "string")) {
                refuse("an array with other properties than its items");
            }
            for (let index = 0; index < value.length; index++)
                dataProperty(value, String(index));
        }
        else {
            const prototype = Object.getPrototypeOf(value);
            if (prototype !== Object.prototype && prototype !== null) {
                refuse(value instanceof Uint8Array ? "bytes" : "an object of a class");
            }
            for (const key of Reflect.ownKeys(value)) {
                if (typeof key === "symbol")
                    refuse("a symbol key");
                dataProperty(value, key);
            }
        }
        if (this.#ancestors.has(value))
            refuse("a cycle");
        this.#ancestors.add(value);
    }
    leave(value) {
        this.#ancestors.delete(value);
    }
}
/** Refuses an accessor or a property that is not enumerable. */
function dataProperty(value, key) {
    const descriptor = Object.getOwnPropertyDescriptor(value, key);
    if (descriptor === undefined || !descriptor.enumerable || !("value" in descriptor)) {
        refuse(`a property "${key}" that is no enumerable data`);
    }
}
function refuse(what) {
    throw invalid("args", `a query's arguments are JSON only, not ${what}`);
}
function canonicalText(value, check, context) {
    chordMetrics(context.telemetry.metrics).counter("chord.data.walks").add(1);
    check.enter(value);
    // JSON.stringify writes -0 as 0.
    if (value === null || typeof value !== "object")
        return JSON.stringify(value);
    const parts = [];
    canonical(value, parts, check);
    check.leave(value);
    return parts.join("");
}
/** Appends the canonical text of the array or object `value` to `parts`, each value inside it checked first. */
function canonical(value, parts, check) {
    if (Array.isArray(value)) {
        parts.push("[");
        for (const [index, item] of value.entries()) {
            if (index > 0)
                parts.push(",");
            check.enter(item);
            // What is no JSON (`undefined` in a list of plugin code's making) is written as nothing, as a join writes it.
            if (item !== null && typeof item === "object") {
                canonical(item, parts, check);
                check.leave(item);
            }
            else
                parts.push(JSON.stringify(item) ?? "");
        }
        parts.push("]");
        return;
    }
    parts.push("{");
    for (const [index, key] of Object.keys(value).sort().entries()) {
        parts.push(index > 0 ? "," : "", JSON.stringify(key), ":");
        const field = value[key];
        check.enter(field);
        if (field !== null && typeof field === "object") {
            canonical(field, parts, check);
            check.leave(field);
        }
        else
            parts.push(`${JSON.stringify(field)}`);
    }
    parts.push("}");
}
/**
 * Whether `principal` is `other`: the same default key (canonical JSON), each computed once per principal object; no
 * principal (`undefined`) is none.
 */
export function samePrincipal(principal, other, context) {
    return principal !== undefined && principalKey(principal, context) === principalKey(other, context);
}
//# sourceMappingURL=principal.js.map