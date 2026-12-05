// `cached` members (ERNDL-1354, design §5 and §10 "Cached tables"): a local contract's member through which other
// objects on the host read the owner's cached tables. `cachedFacts({ links: { row, key, where?, indexes?, ordered? }
// })` declares a record of named caches: each cache's row schema, its key, the condition on its table's columns its
// rows hold (`where`, ERNDL-1390) and the indexes and ordered indexes readers may read, as the owner's own forms
// (`cache-forms.ts`); `cached(facts)` makes it a member. The owner implements it with its `self.cache` handles by name
// (checked: the rows, the key, the `where` and every declared form; the owner may keep more indexes of its own); a
// holder's reference has a read handle per cache, with no reads of its own: a step check's `read` reads it.
import { ByEq, ByPrefix, formNormal, orderedNormal, whereNormal, } from "./cache-forms.js";
import { snapshotSchema } from "./snapshot.js";
/** A record of named caches: their declarations, and the data contracts keep of them. */
export class CachedFacts {
    facts;
    data;
    constructor(facts, data) {
        this.facts = facts;
        this.data = data;
    }
}
/**
 * Declares a record of named caches: each with the schema of its rows (an `obj(...)` of the owner's cached columns),
 * its key, the rows it keeps (`where`, as the owner's cache declares it) and the indexes and ordered indexes readers
 * may read (`byEq`, `byPrefix`, as the owner's spec declares them).
 */
export function cachedFacts(facts) {
    // Declaration policy: JavaScript callers reach these checks.
    if (typeof facts !== "object" || facts === null || Array.isArray(facts)) {
        throw new Error("cachedFacts(facts): expected an object of caches by name");
    }
    const data = new Map(Object.entries(facts).map(([name, fact]) => [name, factData(fact, `cachedFacts.${name}`)]));
    if (data.size === 0)
        throw new Error("cachedFacts(facts): at least one cache");
    return new CachedFacts(facts, data);
}
/** One cache's data, its declaration checked: an object row schema; key and form columns its required fields. */
function factData(fact, path) {
    if (typeof fact !== "object" || fact === null)
        throw new Error(`${path}: expected { row, key, where?, indexes?, ordered? }`);
    const row = snapshotSchema(fact.row, `${path}.row`);
    const fields = rowFields(row, path);
    if (!Array.isArray(fact.key) || fact.key.length === 0)
        throw new Error(`${path}.key: at least one field`);
    for (const field of fact.key)
        checkField(fields, field, `${path}.key`, KEY_TYPES);
    const where = whereNormal(checkedWhere(fact.where, `${path}.where`));
    const indexes = new Map();
    for (const [name, form] of Object.entries(fact.indexes ?? {})) {
        checkForm(fields, form, `${path}.indexes.${name}`);
        indexes.set(name, formNormal(form));
    }
    const ordered = new Map();
    for (const [name, form] of Object.entries(fact.ordered ?? {})) {
        const at = `${path}.ordered.${name}`;
        if (!(form.by instanceof ByEq))
            throw new Error(`${at}: expected by: byEq(...)`);
        checkForm(fields, form.by, `${at}.by`);
        for (const field of form.order)
            checkField(fields, field, `${at}.order`, INDEX_TYPES);
        ordered.set(name, orderedNormal(form));
    }
    const sorted = (map) => Object.fromEntries([...map].sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0)));
    // A cache without a `where` keeps its normal form, so the fingerprints of facts declared before it stay.
    const normal = {
        row: row.normal,
        key: [...fact.key],
        ...(fact.where === undefined ? {} : { where }),
        indexes: sorted(indexes),
        ordered: sorted(ordered),
    };
    return { row, key: [...fact.key], where, indexes, ordered, normal };
}
/** The JSON types a key field may have: a cache's key columns are `str` or `int`. */
const KEY_TYPES = new Set(["string", "integer"]);
/** The JSON types an index field may have: a cache's index columns are `str`, `int` or `bool`. */
const INDEX_TYPES = new Set(["string", "integer", "boolean"]);
/** The required fields of an object row schema's normal form, with their JSON types. */
function rowFields(row, path) {
    // A snapshot's normal form is an object of keywords; an object schema's lists its properties.
    const normal = row.normal;
    if (normal.type !== "object" || typeof normal.properties !== "object" || normal.properties === null) {
        throw new Error(`${path}.row: expected an obj(...) of the cache's columns`);
    }
    const required = new Set(Array.isArray(normal.required) ? normal.required : []);
    const properties = normal.properties;
    return new Map(Object.entries(properties)
        .filter(([field]) => required.has(field))
        .map(([field, schema]) => [field, typeof schema.type === "string" ? schema.type : undefined]));
}
/** Checks `field` as a required field of one of `types`. */
function checkField(fields, field, path, types) {
    if (!fields.has(field))
        throw new Error(`${path}: "${field}" is no required field of the row`);
    const type = fields.get(field);
    if (type === undefined || !types.has(type))
        throw new Error(`${path}: "${field}" is not of ${[...types].join(", ")}`);
}
/**
 * A facts' `where`, checked: names and scalar values. Its columns are the table's, which a record need not hold, so
 * they are not checked against the row's fields; the owner's cache is checked against its table, and the member check
 * compares the two.
 */
function checkedWhere(where, path) {
    if (where === undefined)
        return undefined;
    if (typeof where !== "object" || where === null || Array.isArray(where)) {
        throw new Error(`${path}: expected an object of column values`);
    }
    const entries = Object.entries(where);
    if (entries.length === 0)
        throw new Error(`${path}: at least one column`);
    for (const [column, value] of entries) {
        const scalar = typeof value === "string" || typeof value === "boolean" || Number.isSafeInteger(value);
        if (!scalar)
            throw new Error(`${path}: "${column}" holds no string, integer or boolean`);
    }
    return where;
}
/** Checks an index form over the row's fields. */
function checkForm(fields, form, path) {
    if (form instanceof ByEq) {
        if (form.columns.length === 0)
            throw new Error(`${path}: byEq needs a field`);
        for (const field of form.columns)
            checkField(fields, field, path, INDEX_TYPES);
    }
    else if (form instanceof ByPrefix) {
        checkField(fields, form.column, path, TEXT_TYPE);
        for (const field of form.eq)
            checkField(fields, field, `${path}.eq`, INDEX_TYPES);
    }
    else
        throw new Error(`${path}: expected byEq(...) or byPrefix(...)`);
}
/** The JSON type a `byPrefix` field has. */
const TEXT_TYPE = new Set(["string"]);
/** A `cached` member's declaration: the record of caches it reads. */
export class CachedMember {
    facts;
    constructor(facts) {
        this.facts = facts;
    }
}
/** Declares a `cached` member of a `local` contract: the owner's caches of `facts`, read by holders on the host. */
export function cached(facts) {
    if (!(facts instanceof CachedFacts))
        throw new Error("cached(facts): expected cachedFacts(...)");
    return new CachedMember(facts);
}
//# sourceMappingURL=cached.js.map