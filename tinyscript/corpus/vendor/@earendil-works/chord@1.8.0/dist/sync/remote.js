// The remote of session sync as its clients see it: slots created once, a session's listing, what creating a slot
// answers, the interfaces of a remote store, and the history a copy applies, read from a listing.
/** The sequence before every commit: a store without commits is at it. */
export const LOG_START = 0;
/**
 * The version of the sync rules this client follows: slots created once at the head, each recording its device, and
 * archive slots. A remote adapter sends it with every request, so a remote that later changes the rules for a session
 * (a handoff to another device) can refuse writers that do not know them. Raised when the rules change, not when a
 * body's encoding does (`LOG_VERSION`).
 */
export const SYNC_PROTOCOL = 1;
/** The remote's history no longer continues from a copy's head, after folding: restore into a fresh store. */
export class HistoryUnavailableError extends Error {
    constructor(head) {
        super(`The remote history does not continue from ${head}`);
        this.name = "HistoryUnavailableError";
    }
}
/**
 * The history a copy at `from` applies, or a restore without `from`. Slots are created once, so at most one batch
 * starts at each sequence and the history is a single chain. A restore starts from the newest full state along it: the
 * newest snapshot or archive slot, whichever ends later.
 */
export function remoteHistory(listing, from) {
    const chain = new Map(listing.batches.map((batch) => [batch.after, batch]));
    let snapshot;
    let at;
    const batches = [];
    if (from === undefined || from === LOG_START) {
        snapshot = listing.snapshots.length === 0 ? undefined : Math.max(...listing.snapshots);
        at = snapshot ?? LOG_START;
    }
    else {
        at = from;
        // A pull that stopped inside a batch finishes it; only one batch can contain the head.
        const inside = listing.batches.find((batch) => batch.after < from && from < batch.to);
        if (inside !== undefined) {
            batches.push(inside);
            at = inside.to;
        }
    }
    for (let next = chain.get(at); next !== undefined; next = chain.get(at)) {
        batches.push(next);
        at = next.to;
    }
    // An archive slot is a full state: a restore starts at the newest one. A copy at `from` gets the chain as it is: an
    // archive slot in it does not apply on top of its store, and `pullSession` refuses it (the host restores fresh).
    const archive = from === undefined || from === LOG_START ? batches.findLastIndex((batch) => batch.archive === true) : -1;
    if (archive >= 0)
        return { batches: batches.slice(archive), head: at };
    return { ...(snapshot === undefined ? {} : { snapshot }), batches, head: at };
}
/** The furthest head the remote's history reaches. */
export function remoteHead(listing) {
    const chain = new Map(listing.batches.map((batch) => [batch.after, batch]));
    let at = LOG_START;
    for (let next = chain.get(at); next !== undefined; next = chain.get(at))
        at = next.to;
    return at;
}
//# sourceMappingURL=remote.js.map