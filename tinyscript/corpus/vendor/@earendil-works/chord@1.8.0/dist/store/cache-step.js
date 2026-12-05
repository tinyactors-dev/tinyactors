// Cached tables in the commit step (ERNDL-1354, design §10 "Cached tables"): the step names the keys a commit changes
// in each cached table (a keyed write its key; a bulk write, before it runs, the keys of its condition, selected in the
// step's transaction), and after the commit's writes reads each one's final row back by key, so the database decides
// the stored values (no second evaluator). The changes become the step's part of its group's overlay and are adopted
// after `COMMIT`, in queue order, inside the commit's batch, where the cache tells its listeners, then each owner's
// commit listeners (`cache-commit.ts`); a refused or rolled-back step adopts nothing. An untouched cached table costs a
// commit nothing.
import { NO_ITEMS } from "../lists.js";
import { chordMetrics } from "../telemetry.js";
import { tellOwners } from "./cache-commit.js";
import { heldConditions } from "./cache-index.js";
import { quote, whereSql } from "./sql.js";
/**
 * Stages, right before a bulk write to `table` (an `updateWhere` assigning `assigned`, or a `deleteWhere`:
 * `undefined`), the selection of the keys it changes: in the step, when a cache keeps the table current and the write
 * can change what it holds (a cached or `where` column), the keys of the rows matching `where`, with the condition the
 * write then uses (at its search's cost). A write assigning no `where` column selects only the rows the cache keeps: a
 * row outside its `where` stays outside, and deleting one changes no cache.
 */
export function stageChangedKeys(table, key, where, assigned) {
    return {
        order: "write",
        apply: async (step) => {
            const cache = step.cached(table);
            if (cache === undefined || (assigned !== undefined && !cache.caches(assigned)))
                return NO_ITEMS;
            const kept = assigned === undefined || !cache.assignsWhere(assigned) ? cache.heldTerms : NO_ITEMS;
            await selectKeys(step, cache, where, kept, key);
            return NO_ITEMS;
        },
    };
}
/**
 * Adds the keys of `cache`'s rows matching `where` and `kept` (the cache's `where` as stored, or none) to the step's
 * changed keys, selected in the step's transaction.
 */
async function selectKeys(step, cache, where, kept, key) {
    const params = [];
    const condition = [whereSql(where, params), ...heldConditions(kept, params)].join(" AND ");
    const rows = await step.all(`SELECT ${key.map(quote).join(", ")} FROM ${quote(cache.table)} WHERE ${condition}`, ...params);
    const keys = step.changedKeys(cache);
    for (const row of rows) {
        const values = key.map((column) => row[column]);
        // A key's identity is its values' JSON in key order (`EncodedKey.id`): a keyed write of it is the same key.
        keys.set(JSON.stringify(values), values);
    }
}
/**
 * Adds the keys of table `table`'s rows holding `value` in `column` to the step's changed keys, when it is cached: a
 * host data delete's, so only the rows the cache keeps.
 */
export async function changedKeysOf(step, table, key, column, value) {
    const cache = step.cached(table);
    if (cache === undefined)
        return;
    await selectKeys(step, cache, { eq: [column, value] }, cache.heldTerms, key);
}
/**
 * The caches' part of one commit: `write` runs in the commit step after the commit's own writes and reads back the
 * changed keys of every cached table; `adopt` hands each cache its changes inside the commit's batch. A transaction
 * stages it when it wrote tables (`tables`, its keyed writes' keys taken in the step), a host data operation with its
 * reads (`tables` undefined: its writes named their keys).
 */
export class CacheRefresh {
    #tables;
    #context;
    /** The last application's changes, and the backend transaction it ran in. */
    #applied = [];
    #transaction;
    /** The staged write that reads back; it writes nothing and records nothing in the outbox. */
    write;
    constructor(tables, context) {
        this.#tables = tables;
        this.#context = context;
        this.write = { order: "write", apply: (step) => this.#refresh(step) };
    }
    async #refresh(step) {
        // A grouped commit that rolled back applies again alone (store.ts): only the last application counts.
        this.#release();
        for (const changes of this.#tables ?? []) {
            const cache = step.cached(changes.handle.sql.table);
            if (cache !== undefined)
                changes.addChangedKeys(cache, step.changedKeys(cache));
        }
        const changed = step.changed;
        if (changed === undefined)
            return NO_ITEMS;
        this.#transaction = step.executor;
        for (const [cache, keys] of changed) {
            const applied = { cache, changes: [] };
            this.#applied.push(applied);
            await readBack(cache, keys, step, applied.changes, this.#context);
        }
        return NO_ITEMS;
    }
    /**
     * Adopts each cache's changes, then tells each cache's listeners, then each owner's commit listeners once with all
     * of its caches the commit changed (`tellOwners`), inside the commit's batch: a listener reading another cache of
     * the commit finds it adopted too.
     */
    adopt() {
        const applied = this.#applied.filter(({ changes }) => changes.length > 0);
        this.#applied = [];
        for (const { cache, changes } of applied)
            cache.adopt(changes, this.#context);
        for (const { cache, changes } of applied)
            cache.tell(changes);
        tellOwners(applied);
    }
    committed() { }
    /** The commit was refused or rolled back: its changes go, with their interned values and its group's overlays. */
    discarded() {
        this.#release();
    }
    /** Lets go of the last application (rolled back or refused): its rows' interned values, its group's overlays. */
    #release() {
        for (const { cache, changes } of this.#applied) {
            for (const { after } of changes)
                if (after !== undefined)
                    cache.release(after);
            cache.dropOverlay(this.#transaction);
        }
        this.#applied = [];
    }
}
/**
 * The changes of `keys` (stored values by identity) to `cache`: every key's final row read back by one statement in the
 * step's transaction, the keys bound as one JSON array (an absent row, or one the cache's `where` leaves out, a
 * deletion; a mapped cache's record of it), its row before taken from the group's overlay or the adopted rows; a row
 * equal in every cached column (a record in every field) is no change. Each change is recorded in the group's overlay
 * and appended to `changes` as it is made (its row after interned), so a failure midway leaves what it took to be
 * released. Counts the keys read back.
 */
async function readBack(cache, keys, step, changes, context) {
    // A cached table the commit wrote without changing a cached key (an update of no cached or `where` column, a bulk
    // write matching no kept row) reads nothing.
    if (keys.size === 0)
        return;
    // A key's identity is its values' JSON in key order (`EncodedKey.id`): the identities joined are the bound array.
    let list = "";
    for (const id of keys.keys())
        list += list === "" ? id : `,${id}`;
    const rows = await step.all(cache.readBack, `[${list}]`);
    // Each row at its key's place in the array; a key with no row (deleted) stays absent.
    const stored = new Array(keys.size);
    for (const row of rows)
        stored[row["~at"]] = row;
    const group = cache.overlayAt(step.executor);
    const { filings } = cache;
    let at = 0;
    for (const params of keys.values()) {
        const found = stored[at++];
        const known = cache.keyOfParams(params);
        const pending = known === undefined ? undefined : group?.row(known);
        const before = pending !== undefined ? pending.row : known === undefined ? undefined : cache.adopted(known);
        // A row its `where` leaves out is absent for the cache: one leaving it is a removal, one entering it an insert.
        const after = found === undefined || !cache.holds(found) ? undefined : cache.recordOf(found, context);
        if (after === undefined ? before === undefined : before !== undefined && cache.same(before, after))
            continue;
        if (after !== undefined)
            cache.intern(after);
        const change = { key: cache.keyOfChange(known, after), before, after };
        changes.push(change);
        cache.overlayFor(step.executor).record(change, filings);
    }
    chordMetrics(context.telemetry.metrics).counter("chord.cache.read_back").add(keys.size);
}
//# sourceMappingURL=cache-step.js.map