// Column sets (slice 14 §5): `defineColumns(name, { columns, key, indexes? })` in a plugin's contract file names the
// scalar columns of one of its tables that other plugins' conditions and joins may read, the table's key, and the
// indexes others may match by. A table spreads `...Set.columns` into its own and declares `exposes: Set`.
import { checkName } from "../contracts/internal.js";
import { columnRecord, describeColumns, } from "./columns.js";
import { ColumnRef } from "./expression.js";
import { indexColumns, orderColumns } from "./table.js";
/** Declares the columns of a table that other plugins' conditions and joins may read. */
export function defineColumns(name, options) {
    return new ColumnSet(name, options);
}
/**
 * A declared column set: its columns, key and indexes, checked once here. `refs` are its column references, for
 * conditions over the set wherever it appears (a query's own table, a joined set, an `exists`).
 */
export class ColumnSet {
    name;
    /** The column schemas as declared: what a table spreads into its own columns. */
    columns;
    byName;
    key;
    indexes;
    refs;
    constructor(name, options) {
        checkName(name, "column set");
        const { columns, key, indexes = {} } = options;
        const described = describeColumns(columns, name);
        for (const column of described) {
            // Declaration policy: a `json(...)` cell has no scalar value a condition could compare.
            if (column.type === "json")
                throw new Error(`${name}: column "${column.name}": json(...) is not in a column set`);
        }
        this.name = name;
        this.columns = columns;
        this.byName = new Map(described.map((column) => [column.name, column]));
        this.key = orderColumns(this.byName, key, `${name}: the key`);
        if (this.key.length === 0)
            throw new Error(`${name}: the key has no column`);
        this.indexes = new Map(Object.entries(indexes).map(([index, names]) => [
            index,
            indexColumns(this.byName, names, `${name}: index "${index}"`),
        ]));
        // One reference per column, tagged with the set: a condition names the side it means by it.
        this.refs = Object.fromEntries(described.map((column) => [column.name, new ColumnRef(column.name, name)]));
    }
}
/**
 * Checks that `table` can expose `set` (declaration policy): every column of the set is a column of the table of
 * the same type and nullability, the keys are equal, and each index of the set is a leading prefix of the key or of one of the
 * table's indexes (which end with the key).
 */
export function checkExposes(table, set) {
    const what = `${table.name}: exposes "${set.name}"`;
    for (const [name, column] of set.byName) {
        const own = table.byName.get(name);
        if (own === undefined)
            throw new Error(`${what}: the table has no column "${name}"`);
        if (!sameColumn(own, column))
            throw new Error(`${what}: column "${name}" is declared differently in the table`);
    }
    if (JSON.stringify(table.key) !== JSON.stringify(set.key))
        throw new Error(`${what}: the keys differ`);
    const paths = [table.key, ...[...table.indexes.values()].map((columns) => indexPath(columns, table.key))];
    for (const [index, columns] of set.indexes) {
        if (!paths.some((path) => columns.every((column, at) => path[at] === column))) {
            throw new Error(`${what}: index "${index}" is no leading prefix of the key or of an index of the table`);
        }
    }
}
/**
 * Refuses a table exposing a set another table declared by the same object exposes (declaration policy: a set name
 * is bound to one table), naming both.
 */
export function checkExposedOnce(definition, declared, label) {
    const set = definition.exposes?.name;
    if (set === undefined)
        return;
    for (const other of declared) {
        if (other.exposes?.name === set) {
            throw new Error(`${label}: column set "${set}" is exposed by tables "${other.name}" and "${definition.name}"`);
        }
    }
}
/**
 * Whether two columns are the same to a reader: the type, whether `opt(...)`, a `host(...)` column's kind. A default
 * is the writer's business.
 */
export function sameColumn(a, b) {
    const [x, y] = [columnRecord(a), columnRecord(b)];
    return x.type === y.type && x.optional === y.optional && x.host === y.host;
}
/** The columns an index is stored by: its own, then the key columns not among them. */
export function indexPath(columns, key) {
    return [...columns, ...key.filter((column) => !columns.includes(column))];
}
//# sourceMappingURL=column-set.js.map