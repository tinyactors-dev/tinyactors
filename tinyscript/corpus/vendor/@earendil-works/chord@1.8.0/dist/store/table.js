// Table definitions (slice 6a §5, §9; decisions "Flat columns", "Restricted names", "Index definitions are recorded"):
// `defineTable(name, { version, columns, key, indexes? })`, checked and materialized once at declaration: its columns,
// its key, its indexes, its fingerprint and the compiled row codec its writes and reads use. A version `evolveTable`
// appends links to the one before it and to the migration between them.
import { checkName, hash64 } from "../contracts/internal.js";
import { checkExposes } from "./column-set.js";
import { columnRecord, describeColumns, } from "./columns.js";
import { columnRefs } from "./expression.js";
import { RowCodec } from "./rows.js";
/**
 * Declares a table: a base version written in full, the first of its history. Later versions come from
 * `evolveTable`; a new base starts a new history.
 */
export function defineTable(name, options) {
    return new TableDefinition(name, options);
}
/** The table form's version: the fingerprints of table definitions are persisted, so their input is versioned. */
export const TABLE_FORM_VERSION = 1;
/** The index name rule. */
export const INDEX_NAME = /^[a-z0-9_]+$/;
/** The name of the index a table's `host(...)` column gets (unless the key starts with it). */
export const HOST_INDEX = "host";
/**
 * A declared table at one version: its columns in declaration order, key, indexes (declared columns; the key is
 * appended when they are rendered), the fingerprint of all of it and the row codec. `C` and `K` type its rows and keys,
 * `V` its version.
 */
export class TableDefinition {
    name;
    version;
    /** The column schemas as declared, which `evolveTable` edits into the next version's. */
    schemas;
    columns;
    byName;
    key;
    indexes;
    /** `hash64` of the columns, key and indexes in `TABLE_FORM_VERSION`'s form. */
    fingerprint;
    /** The columns as the `table` write records them. */
    record;
    rows;
    /** One reference per column, for the `(t) => …` callbacks of queries and writes. */
    refs;
    /** Its `host(...)` column, if it has one: its rows belong to hosts of that column's kind. */
    hostColumn;
    /** The version before this one and the migration from it; `undefined` for a base. */
    evolution;
    /** The column set this version exposes to other plugins, if any (not part of the fingerprint). */
    exposes;
    constructor(name, options, evolution) {
        checkName(name, "table");
        const { version, columns, key, indexes = {}, exposes } = options;
        // Declaration policy: JavaScript callers reach these checks.
        if (!Number.isSafeInteger(version) || version < 1)
            throw new Error(`${name}: version ${version} is not a positive integer`);
        this.name = name;
        this.version = version;
        this.schemas = columns;
        this.columns = describeColumns(columns, name);
        this.byName = new Map(this.columns.map((column) => [column.name, column]));
        this.key = orderColumns(this.byName, key, `${name}: the key`);
        if (this.key.length === 0)
            throw new Error(`${name}: the key has no column`);
        const declared = new Map(Object.entries(indexes).map(([index, columns]) => {
            if (!INDEX_NAME.test(index))
                throw new Error(`${name}: index "${index}": expected [a-z0-9_]+`);
            return [index, indexColumns(this.byName, columns, `${name}: index "${index}"`)];
        }));
        this.hostColumn = hostColumnOf(this.columns, this.key, declared, name);
        this.indexes = declared;
        this.record = Object.fromEntries(this.columns.map((column) => [column.name, columnRecord(column)]));
        this.fingerprint = tableFingerprint(this.record, this.key, this.indexes);
        this.rows = new RowCodec(this.columns, this.key, name);
        this.refs = columnRefs(this.columns);
        this.evolution = evolution;
        if (exposes !== undefined)
            checkExposes(this, exposes);
        this.exposes = exposes;
    }
    /** The column `name`; an unknown one throws (`what` names the use). */
    column(name, what) {
        const column = this.byName.get(name);
        if (column === undefined)
            throw new Error(`${this.name}: ${what}: no column "${name}"`);
        return column;
    }
}
/**
 * The table's `host(...)` column (at most one, declaration policy), its index `host` added to `indexes` unless the key
 * starts with it; a declared index of that name must be exactly that index (an `evolveTable` carries it over so).
 */
function hostColumnOf(columns, key, indexes, table) {
    const hosts = columns.filter((column) => column.type === "str" && column.host !== undefined);
    if (hosts.length > 1)
        throw new Error(`${table}: more than one host(...) column`);
    const [column] = hosts;
    const declared = indexes.get(HOST_INDEX);
    const index = column === undefined || key[0] === column.name ? undefined : [column.name];
    if (declared !== undefined && (index === undefined || declared.length !== 1 || declared[0] !== column.name)) {
        throw new Error(`${table}: index "${HOST_INDEX}" is the host(...) column's own`);
    }
    if (index !== undefined)
        indexes.set(HOST_INDEX, index);
    return column;
}
/**
 * Checks `names` as key or order columns of a table whose columns are `byName`: existing, non-`opt` `str` or `int`, no
 * column twice (declaration policy: JavaScript callers reach it); `what` names the use in errors.
 */
export function orderColumns(byName, names, what) {
    return checkedColumns(byName, names, what, ORDER_TYPES, "a non-opt str() or int() column");
}
/**
 * Checks `names` as the columns of an index (ERNDL-1317): as `orderColumns`, and non-`opt` `bool` columns too (stored
 * as 0 and 1: an equality on one is as selective as the rows it splits).
 */
export function indexColumns(byName, names, what) {
    return checkedColumns(byName, names, what, INDEX_TYPES, "a non-opt str(), int() or bool() column");
}
const ORDER_TYPES = new Set(["str", "int"]);
const INDEX_TYPES = new Set(["str", "int", "bool"]);
/** `names` checked as columns of `byName` of the `types` given (`allowed` names them in errors), none twice. */
function checkedColumns(byName, names, what, types, allowed) {
    if (!Array.isArray(names))
        throw new Error(`${what}: expected an array of column names`);
    if (new Set(names).size !== names.length)
        throw new Error(`${what}: a column occurs twice`);
    for (const name of names) {
        const column = byName.get(name);
        if (column === undefined)
            throw new Error(`${what}: no column "${name}"`);
        if (column.optional || !types.has(column.type))
            throw new Error(`${what}: column "${name}" is not ${allowed}`);
    }
    return [...names];
}
/** The fingerprint of a table's columns, key and indexes; column and index names sorted (their order is no change). */
export function tableFingerprint(columns, key, indexes) {
    const value = { columns: sorted(Object.entries(columns)), key, indexes: sorted([...indexes]) };
    return hash64(JSON.stringify({ tableFormVersion: TABLE_FORM_VERSION, value }));
}
function sorted(entries) {
    return Object.fromEntries(entries.sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0)));
}
//# sourceMappingURL=table.js.map