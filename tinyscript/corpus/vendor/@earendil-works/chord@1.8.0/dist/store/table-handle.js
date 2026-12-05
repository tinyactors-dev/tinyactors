// Table handles (slice 6a §6; decision "Query runner"): what `self.table(Def)` returns, one per attempt and table: reads
// of committed rows (`page`, `rows`, `get`, `count`) through the store's guarded reads, and what a transaction's
// writes to the table are staged with; a handle of an older version than the stored table is refused (R15, slice 7b).
import { ChordError } from "../data/index.js";
import { invalid } from "../data/internal.js";
import { listedValues } from "./expression.js";
import { readPage } from "./page.js";
import { ReadPlan } from "./read-plan.js";
import { TableSql } from "./sql.js";
/**
 * Every row of `q`, read by `read` a page at a time (`rows()` of a table handle and of a transaction), `rowsPage(q)`
 * rows a page.
 */
export async function* pagedRows(q, read) {
    const limit = rowsPage(q);
    let after;
    do {
        const page = await read(limit, after === undefined ? {} : { after });
        yield* page.items;
        after = page.next;
    } while (after !== undefined);
}
/** The rows `rows()` reads per page at least (rule 17). */
const ROWS_PAGE = 100;
/**
 * The rows a page of `rows()` over `q` reads: `ROWS_PAGE`, or the values its condition binds in its lists when they are
 * more. Every page binds the whole list again (SQLite parses and sorts it per statement), so pages of at least its
 * length bind it at most once per that many rows: n listed values cost at most n + rows values bound over all pages,
 * not n per 100 rows. The price is the prefetch: a page reads up to `max(100, n) + 1` rows before its first row is
 * yielded (where the listed column has no index, SQLite may scan far for them); `page(q, limit)` reads smaller pages.
 */
export function rowsPage(q) {
    return q.condition === undefined ? ROWS_PAGE : Math.max(ROWS_PAGE, listedValues(q.condition));
}
/** A table handle: the definition the attempt declared, the table's SQL name and statements, the store. */
export class TableHandle {
    definition;
    sql;
    store;
    owner;
    constructor(definition, sqlName, store, owner) {
        this.definition = definition;
        this.sql = new TableSql(sqlName, definition.columns, definition.rows.physical, definition.key);
        this.store = store;
        this.owner = owner;
    }
    async page(q, limit, context, options = {}) {
        const page = await readPage(this.store, this.#plan(q, "rows"), limit, options.after, context);
        const items = page.stored.map((row) => this.decode(row, context));
        return page.next === undefined ? { items } : { items, next: page.next };
    }
    rows(q, context) {
        return pagedRows(q, (limit, options) => this.page(q, limit, context, options));
    }
    async get(key, context) {
        this.owner.assertLive();
        this.assertVersion();
        const encoded = this.definition.rows.key(key, "get");
        const stored = await this.store.read((executor) => executor.get(this.sql.get, ...encoded.params), context);
        return stored === undefined ? undefined : this.decode(stored, context);
    }
    async count(q, context) {
        const statement = this.#plan(q, "count").count();
        const row = await this.store.read((executor) => executor.get(statement.sql, ...statement.params), context);
        return row?.count ?? 0;
    }
    /**
     * The plan of a read of `q` through this handle, checked: the object is live, the handle's version is the store's,
     * the query is of this table and joins nothing (a handle reads its own table's rows; a joined query is a named
     * query's, which maps the pair). Its `exists` are compiled against the store's bindings.
     */
    #plan(q, shape) {
        this.owner.assertLive();
        this.assertVersion();
        if (q.table !== this.definition) {
            throw invalid("args", `${this.owner.label}: a query of table "${q.table.name}" run on "${this.definition.name}"`);
        }
        if (q.joined !== undefined) {
            throw invalid("args", `${this.owner.label}: a joined query is read as a named query, not through a table`);
        }
        return new ReadPlan(q, this.sql.table, {}, shape, this.store.reads);
    }
    /**
     * The version fence of old table handles (R15): once the store's table is at a newer version than this handle's
     * definition (a reload's new code migrated it), old code still running (a call cut off at its restart's seal) reads
     * and writes it no more (`released/version`), so it never issues SQL for a dropped column.
     */
    assertVersion() {
        const stored = this.store.tableVersion(this.sql.table);
        if (stored === undefined || stored <= this.definition.version)
            return;
        const { name, version } = this.definition;
        const message = `${this.owner.label}: table "${name}" of version ${version}; the store has version ${stored}`;
        throw new ChordError({ code: "released", reason: "version", message });
    }
    /** A stored row as reads return it; one the code cannot read fails the owner and throws. */
    decode(stored, context) {
        try {
            // The codec decodes by the definition's columns: a row of them.
            return this.definition.rows.decode(stored, context);
        }
        catch (error) {
            const failure = error instanceof ChordError
                ? error
                : new ChordError({ code: "unavailable", message: String(error) }, { cause: error });
            this.owner.fail(failure);
            throw failure;
        }
    }
}
//# sourceMappingURL=table-handle.js.map