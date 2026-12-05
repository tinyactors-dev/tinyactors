// The store for adapters (slice 6b §2.1, D1, D2): what an owner outside Chord's objects (Durable's `StoreStorage`) uses
// to keep its data in the store as declared tables and engine documents: its tables declared and prepared under its
// owner name (claimed, the path `self.table` takes), rows encoded at staging and written in a step with what only the
// step knows, and its reads. Internal for adapters; apps use `openStore` and objects.
import { checkName } from "../contracts/internal.js";
import { TableSql, tableSqlName } from "./sql.js";
import { prepareTables } from "./table-migration.js";
/**
 * The tables of one owner name in a store: each declared once (its SQL name `"<owner>:<table>"` claimed for
 * `claimant`), then prepared together (created at their newest version or migrated, as `self.table`'s are).
 */
export class StoreOwnerTables {
    store;
    owner;
    #claimant;
    #tables = [];
    /** `owner` is a restricted name (lowercase `[a-z0-9@/._~-]`): it becomes the first part of SQL names. */
    constructor(store, owner, claimant) {
        checkName(owner, "An owner name");
        this.store = store;
        this.owner = owner;
        this.#claimant = claimant;
    }
    /** Declares `definition` under the owner, claiming its SQL name (held by another: `invalid/args`). */
    declare(definition) {
        const table = new OwnerTable(definition, tableSqlName(this.owner, definition.name));
        this.store.claims.table(table.sql.table, this.#claimant);
        this.#tables.push(table);
        return table;
    }
    /** Brings every declared table to its definition: created fresh, or migrated eagerly in their commits. */
    prepare(context) {
        const tables = this.#tables.map(({ definition, sql }) => ({ definition, table: sql.table }));
        const fence = { admit: () => true, adopt: () => { } };
        return prepareTables(tables, this.store, fence, this.owner, context);
    }
}
/** One declared table of an owner: its rows encoded and written in a step, its reads by key and by query. */
export class OwnerTable {
    definition;
    sql;
    constructor(definition, table) {
        this.definition = definition;
        this.sql = new TableSql(table, definition.columns, definition.rows.physical, definition.key);
    }
    /** `row` checked and encoded for a `put` (a trust boundary, rule 8: at staging, before the queue). */
    encode(row) {
        return this.definition.rows.put(row, this.definition.version);
    }
    /**
     * Writes `encoded` in `step` (an upsert) and returns the `put` as recorded; `stamp` names an `int` column that takes
     * the step's seq (Durable's `entries.commit_seq`), in the row and in the record.
     */
    async put(step, encoded, stamp) {
        const { version } = this.definition;
        const { table } = this.sql;
        if (stamp === undefined) {
            await step.run(this.sql.put, ...encoded.params);
            return { kind: "put", table, row: encoded.row, version, columns: encoded.columns };
        }
        const params = [...encoded.params];
        params[this.definition.rows.physical.indexOf(stamp)] = step.seq;
        await step.run(this.sql.put, ...params);
        return { kind: "put", table, row: { ...encoded.row, [stamp]: step.seq }, version, columns: encoded.columns };
    }
    /** The row with the key `params` (in key order), decoded. */
    async get(executor, params, context) {
        const stored = await executor.get(this.sql.get, ...params);
        return stored === undefined ? undefined : this.definition.rows.decode(stored, context);
    }
    /**
     * A read compiled once (the store's query vocabulary rendered to SQL): `columns` of the rows `where` matches in
     * `order`. The values in `where` only shape it: each is a `?` the caller binds in the order the conditions take
     * them, then the limit. Adapters keep their fixed reads so: no SQL is rendered per call.
     */
    prepare(columns, where, order) {
        return this.sql.select(where, order, undefined, 0, columns).sql;
    }
    /** `prepare` for the first row only: the caller binds no limit (`LIMIT 1` is in the text). */
    prepareFirst(columns, where, order) {
        return this.sql.first(where, order, columns).sql;
    }
    /**
     * The version of `json(...)` column `column`: at 1 every stored cell is at 1 (none is older, a newer one fails the
     * owner when its table is prepared), so a read may leave the version column out.
     */
    jsonVersion(column) {
        const found = this.definition.column(column, "jsonVersion");
        if (found.type !== "json")
            throw new Error(`${this.definition.name}: column "${column}" is no json(...) column`);
        return found.json.version;
    }
    /** A point lookup compiled once: `columns` of the row whose key the caller binds, in key order. */
    prepareGet(columns) {
        return this.sql.getColumns(columns);
    }
    /**
     * The read of `json(...)` column `column`'s stored cells (`text` written at `version`, migrated on access), made
     * once: an adapter selecting the cell itself reads it so.
     */
    reader(column) {
        const found = this.definition.column(column, "reader");
        if (found.type !== "json")
            throw new Error(`${this.definition.name}: column "${column}" is no json(...) column`);
        // At version 1 a cell is the JSON it was written as: no version to compare, nothing to migrate.
        if (found.json.version === 1)
            return (text) => JSON.parse(text);
        const what = `${this.sql.table}.${column}`;
        return (text, version, context) => found.json.read(text, version, what, context);
    }
    /** Up to `limit` rows matching `where` in `order`, decoded. */
    async select(executor, where, order, limit, context) {
        const statement = this.sql.select(where, order, undefined, limit);
        const stored = await executor.all(statement.sql, ...statement.params);
        return stored.map((row) => this.definition.rows.decode(row, context));
    }
}
//# sourceMappingURL=adapter.js.map