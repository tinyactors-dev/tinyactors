// Table writes (slice 6a §5, §7, §9; S17; decisions "Writes carry their versions", "Index definitions are recorded"):
// the recorded form of every table write, the staged writes a transaction or an activation hands the commit step
// (their SQL rendered at staging, rule 8), and the appliers of the schema writes, which render DDL from the record.
import { versionColumn } from "./rows.js";
import { columnSql, createIndexSql, createTableSql, dropIndexSql, quote } from "./sql.js";
/** The versions of the `json(...)` columns of `definition` that `set` writes, which its statement stamps. */
export function jsonVersions(definition, set) {
    const versions = new Map();
    for (const name of Object.keys(set)) {
        const column = definition.byName.get(name);
        if (column.type === "json")
            versions.set(name, column.json.version);
    }
    return versions;
}
/** The `columns` a write records: the versions of the `json(...)` columns it sets to a value (a clear has none). */
export function recordedVersions(set, versions) {
    const columns = {};
    for (const [column, version] of versions)
        if (set[column] !== null)
            columns[column] = version;
    return columns;
}
/** Stages a `table` write: the table created when the store does not have it yet, its record replaced otherwise. */
export function stageTable(write) {
    return { order: "write", apply: async (step) => [await applyTable(step, write)] };
}
/** Stages an `index` write. */
export function stageIndex(write) {
    return { order: "write", apply: async (step) => [await applyIndex(step, write)] };
}
/** Stages one edit of the migration of `table` to `version` as its `alter`, `index` or `dropIndex` write. */
export function stageEdit(table, version, edit) {
    switch (edit.kind) {
        case "index":
            return stageIndex({ kind: "index", table, name: edit.name, columns: edit.columns });
        case "dropIndex": {
            const write = { kind: "dropIndex", table, name: edit.name };
            return { order: "write", apply: async (step) => [await applyDropIndex(step, write)] };
        }
        default: {
            const write = { kind: "alter", table, version, edit };
            return { order: "write", apply: async (step) => [await applyAlter(step, write)] };
        }
    }
}
/** Stages a `put` of an encoded row with its `INSERT OR REPLACE` (an upsert: the whole row replaced). */
export function stagePut(sql, table, row, version) {
    const write = { kind: "put", table, row: row.row, version, columns: row.columns };
    return {
        order: "write",
        apply: async (step) => {
            await step.run(sql, ...row.params);
            step.rows++;
            return [write];
        },
    };
}
/**
 * Stages an `update` of one row by key; its count (0 for an absent key) is recorded, and `version` when the statement stamps
 * the row's `$v` (a migration's `rows` step).
 */
export function stageUpdate(statement, table, key, set, columns, version) {
    const stamped = version === undefined ? {} : { version };
    return counted(statement, (count) => ({ kind: "update", table, key, set, columns, count, ...stamped }));
}
/** Stages a `delete` of one row by key; its count is recorded. */
export function stageDelete(statement, table, key) {
    return counted(statement, (count) => ({ kind: "delete", table, key, count }));
}
/**
 * Stages an `updateWhere`: one statement, its count recorded (a replica affecting another count stops, S17), and `version`
 * when it stamps the rows' `$v` (a migration's `update` step).
 */
export function stageUpdateWhere(statement, table, where, set, columns, version) {
    const stamped = version === undefined ? {} : { version };
    return counted(statement, (count) => ({ kind: "updateWhere", table, where, set, columns, count, ...stamped }));
}
/** Stages a `deleteWhere`: one statement, its count recorded. */
export function stageDeleteWhere(statement, table, where) {
    return counted(statement, (count) => ({ kind: "deleteWhere", table, where, count }));
}
function counted(statement, record) {
    return {
        order: "write",
        apply: async (step) => {
            const count = await step.runCounted(statement.sql, ...statement.params);
            step.rows += count;
            return [record(count)];
        },
    };
}
/** Applies a `table` write: `CREATE TABLE` when the store does not have the table yet, then its record. */
export async function applyTable(step, write) {
    const existing = step.table(write.table);
    if (existing === undefined)
        await step.run(createTableSql(write.table, write.columns, write.key));
    const { table, version, state, columns, key, fingerprint } = write;
    step.tables.set(table, { table, version, state, columns, key, fingerprint, indexes: existing?.indexes ?? {} });
    return write;
}
/** Applies an `index` write: `CREATE INDEX` and the record's index. */
export async function applyIndex(step, write) {
    const existing = recorded(step, write.table);
    await step.run(createIndexSql(write.table, write.name, write.columns, existing.key));
    step.tables.set(write.table, { ...existing, indexes: { ...existing.indexes, [write.name]: write.columns } });
    return write;
}
/** Applies a `dropIndex` write: `DROP INDEX` and the record without it. */
export async function applyDropIndex(step, write) {
    const existing = recorded(step, write.table);
    await step.run(dropIndexSql(write.table, write.name));
    const { [write.name]: _dropped, ...indexes } = existing.indexes;
    step.tables.set(write.table, { ...existing, indexes });
    return write;
}
/** Applies an `alter` write: its DDL (a `json(...)` column's version column follows it) and the record's change. */
export async function applyAlter(step, write) {
    const existing = recorded(step, write.table);
    const { edit } = write;
    const id = quote(write.table);
    switch (edit.kind) {
        case "rename": {
            const json = existing.columns[edit.from]?.type === "json";
            await step.run(`ALTER TABLE ${id} RENAME COLUMN ${quote(edit.from)} TO ${quote(edit.to)}`);
            if (json) {
                const [from, to] = [versionColumn(edit.from), versionColumn(edit.to)];
                await step.run(`ALTER TABLE ${id} RENAME COLUMN ${quote(from)} TO ${quote(to)}`);
            }
            const rename = (column) => (column === edit.from ? edit.to : column);
            const columns = Object.entries(existing.columns).map(([name, column]) => [rename(name), column]);
            const indexes = Object.entries(existing.indexes).map(([name, on]) => [name, on.map(rename)]);
            step.tables.set(write.table, {
                ...existing,
                columns: Object.fromEntries(columns),
                key: existing.key.map(rename),
                indexes: Object.fromEntries(indexes),
            });
            break;
        }
        case "add":
            for (const definition of columnSql(edit.name, edit.column)) {
                await step.run(`ALTER TABLE ${id} ADD COLUMN ${definition}`);
            }
            step.tables.set(write.table, { ...existing, columns: { ...existing.columns, [edit.name]: edit.column } });
            break;
        case "drop": {
            const json = existing.columns[edit.name]?.type === "json";
            await step.run(`ALTER TABLE ${id} DROP COLUMN ${quote(edit.name)}`);
            if (json)
                await step.run(`ALTER TABLE ${id} DROP COLUMN ${quote(versionColumn(edit.name))}`);
            const { [edit.name]: _dropped, ...columns } = existing.columns;
            step.tables.set(write.table, { ...existing, columns });
            break;
        }
        case "json":
            step.tables.set(write.table, { ...existing, columns: { ...existing.columns, [edit.name]: edit.column } });
            break;
    }
    return write;
}
/** The record of `table` in `step`; a write for a table the store does not have fails the step. */
function recorded(step, table) {
    const record = step.table(table);
    // Memory and disk disagree: the step fails, which stops the store.
    if (record === undefined)
        throw new Error(`table ${table}: not in the store`);
    return record;
}
//# sourceMappingURL=table-writes.js.map