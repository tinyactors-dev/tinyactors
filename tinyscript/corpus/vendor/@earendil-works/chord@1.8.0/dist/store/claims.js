// Claims (slice 6b "owner names and claims", "claims per table and per document namespace"): what can collide in a
// store is claimed once, in memory: a table by its SQL name, documents by `(owner, namespace)`. A claim is held by its
// claimant (an object, a `StoreStorage`) until its end releases every claim it holds. While a batch applies, nothing
// is claimed: batch apply and owners exclude each other both ways.
import { invalid } from "../data/internal.js";
/** A store's claims, by key; one claimant per key. */
export class Claims {
    #holders = new Map();
    #keys = new Map();
    /** Whether a batch applies now: no claim is taken meanwhile. */
    #locked = false;
    /** Whether any claimant holds a claim (batch apply is refused then: its memory would go stale). */
    get held() {
        return this.#keys.size > 0;
    }
    /** Claims table `table` (its SQL name) for `claimant`; held by another: `invalid/args`. */
    table(table, claimant) {
        this.#claim(`table ${JSON.stringify(table)}`, claimant);
    }
    /** Claims the documents of `owner` in `namespace` for `claimant`; held by another: `invalid/args`. */
    documents(owner, namespace, claimant) {
        this.#claim(`documents ${JSON.stringify([owner, namespace])}`, claimant);
    }
    /** Throws as `table` would for `claimant`, claiming nothing (a reload's staging checks its declarations). */
    assertTable(table, claimant) {
        this.#assert(`table ${JSON.stringify(table)}`, claimant);
    }
    /** Throws as `documents` would for `claimant`, claiming nothing. */
    assertDocuments(owner, namespace, claimant) {
        this.#assert(`documents ${JSON.stringify([owner, namespace])}`, claimant);
    }
    /** Refuses every claim (`invalid/args`) until the returned unlock: a batch applies meanwhile. */
    lock() {
        this.#locked = true;
        return () => {
            this.#locked = false;
        };
    }
    /** Releases every claim `claimant` holds. */
    release(claimant) {
        for (const key of this.#keys.get(claimant) ?? [])
            this.#holders.delete(key);
        this.#keys.delete(claimant);
    }
    #claim(key, claimant) {
        this.#assert(key, claimant);
        if (this.#holders.get(key) === claimant)
            return;
        this.#holders.set(key, claimant);
        const keys = this.#keys.get(claimant);
        if (keys === undefined)
            this.#keys.set(claimant, [key]);
        else
            keys.push(key);
    }
    /** Refuses `key` to `claimant` while a batch applies or another claimant holds it. */
    #assert(key, claimant) {
        if (this.#locked)
            throw invalid("args", `store: ${key} cannot be claimed while a batch applies`);
        const holder = this.#holders.get(key);
        if (holder !== undefined && holder !== claimant)
            throw invalid("args", `store: ${key} is claimed by ${holder.label}`);
    }
}
//# sourceMappingURL=claims.js.map