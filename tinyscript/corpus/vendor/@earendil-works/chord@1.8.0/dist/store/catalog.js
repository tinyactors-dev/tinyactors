// The catalog (slice 6a §2, §5): the table definitions the store records (version, state, columns, key, fingerprint,
// indexes), read once at open, changed only by `table`, `index`, `dropIndex` and `alter` writes inside a step, and in
// memory again only after `COMMIT` returned.
import { TABLES } from "./schema.js";
/** Every recorded table, by SQL name. */
export async function readCatalog(executor) {
    const rows = await executor.all(`SELECT name, definition FROM ${TABLES.tables}`);
    return new Map(rows.map(({ name, definition }) => [name, JSON.parse(definition)]));
}
/** Writes the table records `step` changed, once each, inside its backend transaction. */
export async function writeCatalog(step) {
    for (const [name, record] of step.tables) {
        const definition = JSON.stringify(record);
        await step.run(`INSERT OR REPLACE INTO ${TABLES.tables} (name, definition) VALUES (?, ?)`, name, definition);
    }
}
//# sourceMappingURL=catalog.js.map