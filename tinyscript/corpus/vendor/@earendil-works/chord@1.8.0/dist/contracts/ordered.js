// Ordered members (ERNDL-1317, D231, D232): `ordered(Row, { key, order, direction })` declares a local contract's
// member whose implementation keeps every row in a declared, total order in memory (`self.ordered`), read by lists
// (`self.list(name, ref.rows, { first })`). The declaration checks the row's key and order fields, makes the effective
// order (the order, then the key fields not in it) and compares rows by it, for Chord's windows and its providers alike.
import { snapshotSchema } from "./snapshot.js";
/**
 * An ordered member's declaration: its rows' schema and order, and the comparison Chord sorts by, which a provider
 * sorts its rows with.
 */
export class OrderedMember {
    schema;
    /** The member as contracts keep it (`OrderedData`). */
    data;
    constructor(schema, data) {
        this.schema = schema;
        this.data = data;
    }
    /** Negative when `a` sorts before `b`, positive after, 0 for one position (rows of one key). */
    compare(a, b) {
        return compareRows(this.data, a, b);
    }
}
/**
 * Declares an ordered member of a `local` contract (D231): rows of `row` (an `obj(...)`) kept in the order of `order`
 * then `key` (required fields of `str()`, `int()`, `num()`, `bool()` or `oneOf(...)`), `direction` for all of them.
 * Strings compare by UTF-16 code unit, numbers by value, `false` before `true`. Its implementation is `self.ordered`.
 */
export function ordered(row, options) {
    // Declaration policy: JavaScript callers reach every check below.
    const item = snapshotSchema(row, "ordered(row)");
    const fields = orderFields(item);
    const key = checkedFields(options.key, fields, "key");
    if (key.length === 0)
        throw new Error("ordered(row, { key }): at least one key field");
    const declared = options.order === undefined ? [] : checkedFields(options.order, fields, "order");
    const direction = options.direction ?? "asc";
    if (direction !== "asc" && direction !== "desc") {
        throw new Error(`ordered(row, { direction }): "asc" or "desc", not ${JSON.stringify(direction)}`);
    }
    const order = [...declared, ...key.filter((field) => !declared.includes(field))];
    return new OrderedMember(row, { item, key, order, direction });
}
/** Compares two rows of `data` by its effective order. */
export function compareRows(data, a, b) {
    const { order } = data;
    for (let at = 0; at < order.length; at++) {
        const field = order[at];
        const compared = compareValues(a[field], b[field]);
        if (compared !== 0)
            return data.direction === "asc" ? compared : -compared;
    }
    return 0;
}
/** Compares a row of `data` with an end (`OrderedEnd`): negative when the row sorts before it, 0 at it. */
export function compareToEnd(data, row, end) {
    const { order } = data;
    for (let at = 0; at < order.length; at++) {
        const compared = compareValues(row[order[at]], end[at]);
        if (compared !== 0)
            return data.direction === "asc" ? compared : -compared;
    }
    return 0;
}
/** The end a row of `data` makes: its values of the effective order. */
export function endOf(data, row) {
    return data.order.map((field) => row[field]);
}
/** Whether two rows of `data` have one key. */
export function sameKey(data, a, b) {
    const { key } = data;
    for (let at = 0; at < key.length; at++)
        if (a[key[at]] !== b[key[at]])
            return false;
    return true;
}
/**
 * A row's key as one value, for a `Map`: the field itself for a key of one field, else its values' JSON (made once per
 * row a splice holds; a key of several fields has no other single value).
 */
export function keyOf(data, row) {
    const { key } = data;
    return key.length === 1 ? row[key[0]] : JSON.stringify(key.map((field) => row[field]));
}
/** Whether two ordered members have one effective order and direction: an end of one is a position of the other. */
export function sameOrder(a, b) {
    return (a.direction === b.direction &&
        a.order.length === b.order.length &&
        a.order.every((field, at) => b.order[at] === field));
}
/** Two scalars of one field: strings by code unit, numbers by value, `false` before `true`. */
function compareValues(a, b) {
    return a < b ? -1 : a > b ? 1 : 0;
}
/** The fields of a row schema that may order and key its rows: required scalars (`OrderField` types). */
function orderFields(item) {
    // A schema's normal form is an object of keywords.
    const normal = item.normal;
    if (normal.type !== "object" || normal.properties === undefined) {
        throw new Error("ordered(row): the row is an obj(...)");
    }
    const required = new Set(normal.required ?? []);
    const fields = new Set();
    for (const [field, schema] of Object.entries(normal.properties)) {
        if (required.has(field) && isScalar(schema))
            fields.add(field);
    }
    return fields;
}
/**
 * Whether a field's normal schema holds one kind of scalar: a string, integer, number or boolean, or literals of one
 * type (values of two types do not compare).
 */
function isScalar(schema) {
    const node = schema;
    if (typeof node.type === "string")
        return SCALAR_TYPES.has(node.type);
    // `oneOf(...)`: a union of literals.
    const literals = node.anyOf;
    if (!Array.isArray(literals) || literals.length === 0)
        return false;
    const type = literalType(literals[0]);
    return type !== undefined && literals.every((each) => literalType(each) === type);
}
/** A literal schema's type (`lit(...)`), `undefined` for anything else. */
function literalType(schema) {
    const node = schema;
    if (typeof node.type !== "string" || !SCALAR_TYPES.has(node.type) || node.const === undefined)
        return undefined;
    return node.type;
}
const SCALAR_TYPES = new Set(["string", "integer", "number", "boolean"]);
/** `names` checked as `what` fields of a row with order fields `fields`: a list of such fields, each once. */
function checkedFields(names, fields, what) {
    if (!Array.isArray(names) || names.some((name) => typeof name !== "string")) {
        throw new Error(`ordered(row, { ${what} }): a list of field names`);
    }
    const seen = new Set();
    for (const name of names) {
        if (seen.has(name))
            throw new Error(`ordered(row, { ${what} }): "${name}" is named twice`);
        seen.add(name);
        if (!fields.has(name)) {
            throw new Error(`ordered(row, { ${what} }): "${name}" is no required str(), int(), num(), bool() or oneOf(...) field of the row`);
        }
    }
    return [...names];
}
//# sourceMappingURL=ordered.js.map