// Schema snapshots: one schema-aware walk checks an app schema against Chord's vocabulary and produces a
// Chord-owned copy and its normal form (the fingerprint input).
import { isJsonValue } from "../json.js";
import { Followed } from "./schema.js";
/** Snapshot of a state, result or params schema. Throws an Error naming `path` for anything outside the vocabulary. */
export function snapshotSchema(source, path) {
    return walk(source, path, "open", new Set());
}
/** Snapshot of a method's arguments: every object schema inside must also be closed (records allowed). */
export function snapshotArguments(source, path) {
    return walk(source, path, "closed", new Set());
}
/** Every supported keyword, grouped by how its value is walked. */
const KEYWORD_GROUPS = {
    schema: "additionalProperties additionalItems",
    schemas: "anyOf allOf prefixItems",
    items: "items",
    schemaMap: "properties patternProperties $defs",
    type: "type",
    required: "required",
    enum: "enum",
    data: "const default $ref $id pattern format minLength maxLength minimum maximum exclusiveMinimum exclusiveMaximum " +
        "multipleOf minItems maxItems uniqueItems minProperties maxProperties readOnly writeOnly",
    annotation: "title description examples $comment deprecated",
};
const KEYWORDS = new Map(Object.entries(KEYWORD_GROUPS).flatMap(([keyword, names]) => names.split(" ").map((name) => [name, keyword])));
const TYPES = new Set(["null", "boolean", "number", "integer", "string", "array", "object", "bytes"]);
const BYTES_KEYWORDS = new Set(["type", "minLength", "maxLength"]);
function walk(source, path, objects, ancestors) {
    if (typeof source === "boolean")
        return { schema: source, normal: source, bytes: false };
    if (source instanceof Followed) {
        throw new Error(`${path}: listOf and whileFollowed mark a state member, not a schema elsewhere`);
    }
    if (!isPlainObject(source))
        throw new Error(`${path}: expected a schema`);
    if (ancestors.has(source))
        throw new Error(`${path}: cyclic schema; use $defs and $ref for recursion`);
    const isBytes = source.type === "bytes";
    ancestors.add(source);
    const schema = [];
    const normal = [];
    let bytes = isBytes;
    for (const [key, value] of ownEntries(source, path)) {
        const keyword = KEYWORDS.get(key);
        if (keyword === undefined || (isBytes && keyword !== "annotation" && !BYTES_KEYWORDS.has(key))) {
            throw new Error(`${path}: unsupported keyword "${key}"`);
        }
        const copy = walkKeyword(keyword, value, `${path}.${key}`, objects, ancestors);
        bytes ||= copy.bytes;
        schema.push([key, copy.schema]);
        // Annotations are dropped on schema nodes only; inside data they are ordinary keys.
        if (keyword !== "annotation")
            normal.push([key, copy.normal]);
    }
    ancestors.delete(source);
    const node = Object.fromEntries(schema);
    if (objects === "closed" && isOpenObject(node)) {
        throw new Error(`${path}: argument objects must be closed (additionalProperties: false)`);
    }
    if (isBytes)
        checkBytesBounds(node, path);
    return { schema: node, normal: Object.fromEntries(normal), bytes };
}
function walkKeyword(keyword, value, path, objects, ancestors) {
    switch (keyword) {
        case "schema":
            return walk(value, path, objects, ancestors);
        case "schemas":
            return walkList(value, path, objects, ancestors);
        case "items":
            return Array.isArray(value)
                ? walkList(value, path, objects, ancestors)
                : walk(value, path, objects, ancestors);
        case "schemaMap": {
            if (!isPlainObject(value))
                throw new Error(`${path}: expected an object of schemas`);
            const entries = ownEntries(value, path).map(([key, item]) => [key, walk(item, `${path}.${key}`, objects, ancestors)]);
            return {
                schema: Object.fromEntries(entries.map(([key, item]) => [key, item.schema])),
                normal: Object.fromEntries(entries.map(([key, item]) => [key, item.normal])),
                bytes: entries.some(([, item]) => item.bytes),
            };
        }
        case "type":
            if (typeof value !== "string" || !TYPES.has(value)) {
                throw new Error(`${path}: unsupported type ${JSON.stringify(value)}`);
            }
            return { schema: value, normal: value, bytes: false };
        case "required": {
            if (!Array.isArray(value) || !value.every((name) => typeof name === "string")) {
                throw new Error(`${path}: expected an array of strings`);
            }
            const names = [...value].sort();
            return { schema: names, normal: names, bytes: false };
        }
        case "enum": {
            const values = data(value, path).normal;
            if (!Array.isArray(values))
                throw new Error(`${path}: expected an array`);
            const sorted = [...values].sort((a, b) => compare(JSON.stringify(a), JSON.stringify(b)));
            return { schema: sorted, normal: sorted, bytes: false };
        }
        case "data":
        case "annotation":
            return data(value, path);
    }
}
function walkList(value, path, objects, ancestors) {
    if (!Array.isArray(value))
        throw new Error(`${path}: expected an array of schemas`);
    const items = Array.from(value, (item, index) => walk(item, `${path}[${index}]`, objects, ancestors));
    return {
        schema: items.map((item) => item.schema),
        normal: items.map((item) => item.normal),
        bytes: items.some((item) => item.bytes),
    };
}
/** A JSON value as a copy with sorted keys; the same copy serves as snapshot and normal form. */
function data(value, path) {
    if (!isJsonValue(value))
        throw new Error(`${path}: expected JSON data (finite numbers, plain objects and arrays)`);
    const copy = sortedCopy(value);
    return { schema: copy, normal: copy, bytes: false };
}
function sortedCopy(value) {
    if (value === null || typeof value !== "object")
        return value;
    if (Array.isArray(value))
        return value.map(sortedCopy);
    const keys = Object.keys(value).sort();
    return Object.fromEntries(keys.map((key) => [key, sortedCopy(value[key])]));
}
/** Data entries sorted by key; symbol keys, accessors and non-enumerable keys (not data) are refused. */
function ownEntries(source, path) {
    const entries = [];
    for (const key of Reflect.ownKeys(source)) {
        if (typeof key === "symbol")
            throw new Error(`${path}: symbol keys are not supported`);
        const descriptor = Object.getOwnPropertyDescriptor(source, key);
        if (!("value" in descriptor))
            throw new Error(`${path}.${key}: accessors are not supported`);
        if (!descriptor.enumerable)
            throw new Error(`${path}.${key}: non-enumerable keys are not supported`);
        entries.push([key, descriptor.value]);
    }
    return entries.sort(([a], [b]) => compare(a, b));
}
function isPlainObject(value) {
    if (typeof value !== "object" || value === null || Array.isArray(value))
        return false;
    const prototype = Object.getPrototypeOf(value);
    return prototype === Object.prototype || prototype === null;
}
/** An object schema that admits unknown fields. A record (pattern properties only) is allowed. */
function isOpenObject(node) {
    const isRecord = "patternProperties" in node && !("properties" in node);
    const isObject = node.type === "object" || "properties" in node;
    return isObject && !isRecord && node.additionalProperties !== false;
}
function checkBytesBounds(node, path) {
    for (const bound of [node.minLength, node.maxLength]) {
        if (bound !== undefined && !(Number.isSafeInteger(bound) && bound >= 0)) {
            throw new Error(`${path}: bytes bounds must be non-negative integers`);
        }
    }
}
function compare(a, b) {
    return a < b ? -1 : a > b ? 1 : 0;
}
//# sourceMappingURL=snapshot.js.map