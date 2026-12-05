// Schema helpers: Chord's short constructors over pi-schema's builders (plain JSON Schema, typed with the values they
// accept), and method, keyed member and event member declarations. The helpers keep the shapes contracts were
// fingerprinted with: literals carry their `type`, `oneOf` is a union of literals, `map` a pattern-property record.
import { arr as arrSchema, bool as boolSchema, bytes as bytesSchema, int as intSchema, nul as nulSchema, num as numSchema, Optional, obj as objSchema, str as strSchema, union as unionSchema, unknown as unknownSchema, } from "@earendil-works/pi-schema";
export { Optional, opt } from "@earendil-works/pi-schema";
export function str(options = {}) {
    const pattern = options.pattern === undefined ? {} : { pattern: options.pattern };
    return strSchema({
        ...limits(options, "minLength", "maxLength"),
        ...pattern,
        ...defaultOf(options),
    });
}
export function num(options = {}) {
    return numSchema({ ...limits(options, "minimum", "maximum"), ...defaultOf(options) });
}
export function int(options = {}) {
    return intSchema({ ...limits(options, "minimum", "maximum"), ...defaultOf(options) });
}
export function bool(options = {}) {
    return boolSchema(defaultOf(options));
}
/** The `default` keyword of `options`, left out when absent (snapshots refuse `undefined`). */
function defaultOf(options) {
    return options.default === undefined ? {} : { default: options.default };
}
/** `null`; also the omitted side of a method. */
export function nul() {
    // The builder's `type: "null"`, typed as such.
    return nulSchema();
}
/** Exactly the given value, with its JSON type (`{ type: "string", const: "a" }`). */
export function lit(value) {
    return { type: typeof value, const: value };
}
/** One of the given literals: a union of `lit(...)` schemas, in order. */
export function oneOf(...values) {
    return { anyOf: values.map((value) => lit(value)) };
}
/** Any of the given schemas. */
export function union(schemas) {
    return unionSchema(schemas);
}
/** A closed object: unknown fields are refused; `opt(...)` marks an optional field. */
export function obj(properties) {
    return objSchema(properties);
}
/** An array, with optional length bounds. */
export function arr(items, options = {}) {
    return arrSchema(items, limits(options, "minItems", "maxItems"));
}
/** A string-keyed record: one pattern property matching every key. */
export function map(value) {
    return { type: "object", patternProperties: { "^.*$": value } };
}
/** Any value. */
export function unknown() {
    return unknownSchema();
}
/**
 * A `Uint8Array` leaf, checked by `instanceof` and length, never enumerated: `{ type: "bytes", minLength?, maxLength? }`
 * (pi-schema's extension of JSON Schema for values that never pass through JSON).
 */
export function bytes(options = {}) {
    return bytesSchema(limits(options, "minLength", "maxLength"));
}
/** Builder options for the given bounds; an absent bound is left out, since snapshots refuse `undefined`. */
function limits(options, min, max) {
    const result = {};
    if (options.min !== undefined)
        result[min] = options.min;
    if (options.max !== undefined)
        result[max] = options.max;
    return result;
}
/** Whether a declared object field is `opt(...)`. */
export function isOptional(value) {
    return value instanceof Optional;
}
/** A method declaration: its argument and result schemas; an omitted side is `null` on the wire. */
export class Method {
    args;
    result;
    constructor(args, result) {
        this.args = args;
        this.result = result;
    }
}
/**
 * A keyed state member's declaration (slice 6a §12): documents of `schema` by string key, or by address of host kind
 * `key` (decision "Documents and table rows can belong to a host"); only in `local` contracts.
 */
export class KeyedMember {
    schema;
    key;
    constructor(schema, key) {
        this.schema = schema;
        this.key = key;
    }
}
/**
 * A `queries` member's declaration (slice 14 §3.1): named queries over one of the object's tables, each with the
 * schema of its arguments, whose rows are values of `item`; only in `local` contracts.
 */
export class QueriesMember {
    item;
    args;
    constructor(item, args) {
        this.item = item;
        this.args = args;
    }
}
/**
 * Declares a `queries` member of a `local` contract: the named queries other objects on the host may read, each
 * with its argument schema (part of the fingerprint). The handle of `self.queries(...)` implements it.
 */
export function queries(item, args) {
    return new QueriesMember(item, args);
}
export function keyed(schema, key) {
    return new KeyedMember(schema, key);
}
/**
 * An event member's declaration in a `local` contract's flat members (decision "Events: fire-and-forget members"): the
 * schema of the JSON values its object emits.
 */
export class EventDeclaration {
    schema;
    constructor(schema) {
        this.schema = schema;
    }
}
/**
 * Declares an event member of a `local` contract, as `keyed(schema)` marks a keyed member: JSON values of `schema` the
 * object emits, delivered once to the references bound to it, never kept (a remote contract lists them under its
 * `events`).
 */
export function event(schema) {
    return new EventDeclaration(schema);
}
/**
 * A followed state member's declaration (ERNDL-1242; decisions 138, 141): a state schema whose member has a value, and
 * runs the reads behind it, only while some holder follows it (a watch, `self.on`, a hold that follows it, a derive
 * someone follows). Made by `listOf(Row)` and `whileFollowed(schema)`; only a state member takes it.
 */
export class Followed {
    schema;
    /** Tells it apart from the other declarations that wrap a schema (`keyed(...)`, `event(...)`) in the types. */
    followed = true;
    constructor(schema) {
        this.schema = schema;
    }
}
/**
 * Marks a state member followed (decision 141): its value exists on a holder only while something follows it there,
 * and the reads its implementation declares run only then; for members costly to keep live. `listOf(Row)` implies it.
 */
export function whileFollowed(schema) {
    return new Followed(schema);
}
/**
 * Declares a list member (decision 138): its value is `{ rows, moreAfter }` of `row`, and it is followed
 * (`whileFollowed`). A `self.list` value may back only a followed member.
 */
export function listOf(row) {
    return new Followed(obj({ rows: arr(row), moreAfter: bool() }));
}
export function method(args, result) {
    return new Method(args ?? nul(), result ?? nul());
}
//# sourceMappingURL=schema.js.map