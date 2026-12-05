// The ids of a cached table's rows, interned (ERNDL-1354, design §10 "Cached tables"): one string per distinct value
// of the key and index columns, however many rows, index entries and dependencies hold it, each with a short number
// that composite row keys are built from (never by joining the values: ids are UUIDs). A value is released when the
// last holder lets go of it.
/**
 * One owner's interned values (the caches of an attempt share them). Numbers grow and are never given again: a key
 * built from a released number names no row ever after (a dependency kept on an absent key stays exact).
 */
export class Interner {
    #values = new Map();
    #next = 0;
    /** The one string for `value`, held once more by its caller (`release` lets go of it). */
    acquire(value) {
        const found = this.#values.get(value);
        if (found !== undefined) {
            found.holders++;
            return found.value;
        }
        this.#values.set(value, { value, id: this.#next++, holders: 1 });
        return value;
    }
    /** Lets go of one hold of `value` (which `acquire` gave); the last one releases it. */
    release(value) {
        const found = this.#values.get(value);
        if (--found.holders === 0)
            this.#values.delete(value);
    }
    /** The short number of `value` while it is held; `undefined`: nothing holds it (no row has it). */
    id(value) {
        return this.#values.get(value)?.id;
    }
    /** How many distinct values are held. */
    get size() {
        return this.#values.size;
    }
}
//# sourceMappingURL=interner.js.map