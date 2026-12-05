// The commit step's working state (slice 6a §3, slice 6b §1.3) and the shape every write takes into it: a write staged
// before the queue (serialized, rule 8), applied inside the step, returning the writes it recorded.
/**
 * One commit step: its backend transaction, its seq, the store's id allocator (D3: ids are taken from it as the
 * writes apply, never copied), the ids of the documents it created, the table records it changed (the store's catalog
 * takes them after `COMMIT`), the statements it ran (`chord.store.statements`) and the table rows its writes changed
 * (`chord.commit`'s `rows`), and the keys of cached tables its writes changed (ERNDL-1354: the step reads them back).
 * Its reads are the step reader of adapters: they see the step's own writes.
 */
export class Step {
    executor;
    seq;
    ids;
    /** The ids of the commit's created documents, in the order of their writes. */
    created = [];
    /** The table records this step changed, by SQL name. */
    tables = new Map();
    #catalog;
    statements = 0;
    /** Table rows its writes changed: a `put` one, the others the count their statement returned. */
    rows = 0;
    /** The store's caches; none for a replica's or an import's step (no owner holds a cache then). */
    #caches;
    /** The keys of cached tables its writes changed: per cache, each key's stored values by identity; made by the first. */
    #changed;
    constructor(executor, seq, ids, catalog, caches) {
        this.executor = executor;
        this.seq = seq;
        this.ids = ids;
        this.#catalog = catalog;
        this.#caches = caches;
    }
    /** The cache keeping table `table` (its SQL name) current, if one does. */
    cached(table) {
        return this.#caches?.get(table);
    }
    /** The changed keys of `cache` so far (its writes add to them), by identity (`EncodedKey.id`). */
    changedKeys(cache) {
        this.#changed ??= new Map();
        let keys = this.#changed.get(cache);
        if (keys === undefined) {
            keys = new Map();
            this.#changed.set(cache, keys);
        }
        return keys;
    }
    /** Every cache its writes changed keys of, with those keys. */
    get changed() {
        return this.#changed;
    }
    /** Every recorded table as this step leaves it so far. */
    records() {
        const records = new Map(this.#catalog);
        for (const [name, record] of this.tables)
            records.set(name, record);
        return [...records.values()];
    }
    /** The record of table `name` as this step leaves it so far. */
    table(name) {
        return this.tables.get(name) ?? this.#catalog.get(name);
    }
    /** Runs one statement. */
    run(sql, ...params) {
        this.statements++;
        return this.executor.run(sql, ...params);
    }
    /** Runs one statement and resolves with the rows it changed. */
    runCounted(sql, ...params) {
        this.statements++;
        return this.executor.runCounted(sql, ...params);
    }
    /** Runs one query for its first row. */
    get(sql, ...params) {
        this.statements++;
        return this.executor.get(sql, ...params);
    }
    /** Runs one query. */
    all(sql, ...params) {
        this.statements++;
        return this.executor.all(sql, ...params);
    }
}
//# sourceMappingURL=step.js.map