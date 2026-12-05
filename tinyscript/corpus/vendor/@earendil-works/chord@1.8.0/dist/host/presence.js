// Presence (§19): `host.references(Type)`, a JSON watchable of the references to objects of one type on this host, one
// entry per reference with the object's params, the reference's principal (remote types) and its incarnation.
import { Source } from "../state/internal.js";
/**
 * The references of one type, made by the host for its first `host.references(Type)` and kept from then on: one entry
 * per reference, added when it binds and removed when it ends, in the batch where that happens (derives over it
 * recompute there). While watched, a batch's changes are folded into the published list once, with one splice op per
 * removal and one for the additions; otherwise the list is built on its next read.
 */
export class References extends Source {
    #entries = new Map();
    /** The list as last published or read; `undefined` once it changed while nobody watched it. */
    #list;
    /** Entries added since `#list`, in order (only while it is defined). */
    #added = [];
    /** Entries of `#list` removed since. */
    #removed = new Set();
    /** The ops folding `#list` forward, for the current batch's frame. */
    #ops = [];
    get value() {
        this.#fold();
        // Entries are JSON: params, a principal and a string.
        return this.#list;
    }
    /** `holder` references `object`, added in the batch running now or the next one. */
    add(object, holder, context) {
        this.batch.within(() => {
            const entry = this.record(object, holder);
            if (this.#follows())
                this.#added.push(entry);
            this.changed();
        }, context);
    }
    /** `holders` of `object` ended, removed in one batch. */
    remove(holders, context) {
        this.batch.within(() => {
            const follows = this.#follows();
            for (const holder of holders) {
                const entry = this.#entries.get(holder);
                if (entry === undefined)
                    continue;
                this.#entries.delete(holder);
                if (!follows)
                    continue;
                const added = this.#added.indexOf(entry);
                if (added === -1)
                    this.#removed.add(entry);
                else
                    this.#added.splice(added, 1);
            }
            this.changed();
        }, context);
    }
    /** Records `holder` without a batch (the list being made) and returns its entry. */
    record(object, holder) {
        const { principal, incarnation } = holder.caller;
        const entry = {
            params: object.params,
            ...(object.served.kind === "remote" && principal !== undefined ? { principal } : {}),
            incarnation,
        };
        this.#entries.set(holder, entry);
        return entry;
    }
    deliver(context) {
        const value = this.value;
        const ops = this.#ops;
        this.#ops = [];
        // Listed once per change: the batch's first delivery carries all of them.
        if (ops.length > 0)
            this.publish(value, ops, false, context);
    }
    /**
     * Whether a change is folded into the published list: while watched (a watch read the list first). Otherwise the
     * list is dropped and built on its next read.
     */
    #follows() {
        if (this.watched && this.#list !== undefined)
            return true;
        this.#list = undefined;
        return false;
    }
    /**
     * Folds the changes since `#list` into a new list, once: a removal is one splice op at its index, the additions one
     * splice op at the end. Builds the list from the entries when there is none.
     */
    #fold() {
        if (this.#list === undefined) {
            this.#list = [...this.#entries.values()];
            this.#added = [];
            this.#removed.clear();
            this.#ops = [];
            return;
        }
        if (this.#added.length === 0 && this.#removed.size === 0)
            return;
        let list = this.#list;
        if (this.#removed.size > 0) {
            const kept = [];
            for (const entry of list) {
                if (this.#removed.has(entry))
                    this.#ops.push(["p", [], kept.length, 1, []]);
                else
                    kept.push(entry);
            }
            this.#removed.clear();
            list = kept;
        }
        if (this.#added.length > 0) {
            this.#ops.push(["p", [], list.length, 0, this.#added]);
            list = [...list, ...this.#added];
            this.#added = [];
        }
        this.#list = list;
    }
}
//# sourceMappingURL=presence.js.map