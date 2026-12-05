// An attempt's cached tables (ERNDL-1354, design §10 "Cached tables"): `self.cache(table, spec)` in the factory of the
// table's owner declares one over a table the factory declared; the activation loads every one after its tables are
// prepared, inside the host data gate and before the object goes live (a failed load fails it `broken`, as a live
// query's first run); the attempt's end takes them out of the store's caches and stops a load under way, and their
// reads throw from then on. The caches of one attempt share one interner (an id held by rows of several of its tables
// is one string) and one commit feed (`self.subscribeCommit`, ERNDL-1389). A restart's successor loads its own afresh.
import { TableCache } from "../store/cache.js";
import { Interner } from "../store/interner.js";
/** The caches one attempt declared, in declaration order, over its host's store, their interner and commit feed. */
export class AttemptCaches {
    #store;
    #interner = new Interner();
    #commits;
    #caches = [];
    constructor(store, commits) {
        this.#store = store;
        this.#commits = commits;
    }
    /**
     * Declares a cache of table `definition` (one the factory declared, `table` its SQL name), its spec checked; one
     * per table. A reload's staging declares into its own, which it never loads.
     */
    declare(definition, table, spec, label) {
        if (this.#caches.some((cache) => cache.table === table)) {
            throw new Error(`${label}: table "${definition.name}" is cached twice`);
        }
        const cache = new TableCache(definition, table, spec, this.#interner, this.#commits, label);
        this.#caches.push(cache);
        return cache;
    }
    /** Whether `value` is one of its caches (a `cached` member's implementation must be). */
    owns(value) {
        return this.#caches.some((cache) => cache === value);
    }
    /**
     * Loads every cache, one after another (each in a turn of the store's commit queue), their throwing change and
     * commit listeners reported to `report`; a failure throws.
     */
    async load(report, context) {
        this.#commits.start(report);
        for (const cache of this.#caches)
            await cache.load(this.#store, report, context);
    }
    /** The attempt ended: its caches leave the store's caches (a load under way stops), their reads throw `error`. */
    end(error) {
        for (const cache of this.#caches)
            cache.end(this.#store, error);
    }
}
//# sourceMappingURL=cached-table.js.map