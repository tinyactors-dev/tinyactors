// The ops of a list's splices (D61, ERNDL-1177; shared with lists over an ordered source, ERNDL-1317): within a
// splice, the rows of a key it takes out and puts back that keep their order relative to each other stay where they
// stand and send their own diff at `["rows", i]`; the other rows taken out and put in are splices of `["rows"]`. No
// whole-value diff.
import { diffRevisions, opAt } from "../delta/index.js";
/**
 * Appends the ops of one splice of a list's rows at `index` of its value to `ops` (`before`: the value's rows, `put`:
 * the rows the splice puts in, as the value holds them: an array of the caller's, which an op may take). The rows that
 * stay where they stand (`staying`) send their own diff at `["rows", i]`, none when one is the same row; the other rows
 * taken out and put in (rows gone, new rows, rows that moved past the ones that stay) are splices, the ones next to
 * each other in one op.
 */
export function spliceOps(splice, keys, before, put, index, ops) {
    const removed = splice.removed.length;
    if (removed === 0 || put.length === 0) {
        // Only rows gone or only new rows (most splices): nothing stays.
        ops.push(["p", ["rows"], index, removed, put]);
        return;
    }
    if (removed === 1 && put.length === 1) {
        // One row out and one in where it stood (an edit in place, most often): it stays when it is of the same key.
        if (keys.sameKey(splice))
            stayOps(before[splice.at], put[0], index, ops);
        else
            ops.push(["p", ["rows"], index, 1, put]);
        return;
    }
    const stays = staying(splice, keys);
    let pending;
    const flush = () => {
        if (pending !== undefined)
            ops.push(["p", ["rows"], pending.at, pending.removed, pending.rows]);
        pending = undefined;
    };
    let o = 0;
    let i = 0;
    let at = index;
    while (o < removed || i < put.length) {
        if (o < removed && stays[o] === GOES) {
            pending ??= { at, removed: 0, rows: [] };
            pending.removed++;
            o++;
        }
        else if (o === removed || stays[o] !== i) {
            // Put in before the next row that stays: rows that stay keep their order, so this one does not stay.
            pending ??= { at, removed: 0, rows: [] };
            pending.rows.push(put[i]);
            i++;
            at++;
        }
        else {
            flush();
            stayOps(before[splice.at + o], put[i], at, ops);
            o++;
            i++;
            at++;
        }
    }
    flush();
}
/** The ops of a row that stays at `at`: its own diff, nothing when it is the same row. */
function stayOps(was, now, at, ops) {
    if (was !== now)
        for (const op of diffRevisions(was, now))
            ops.push(opAt(["rows", at], op));
}
/** A row taken out that does not stay (`staying`). */
const GOES = -1;
/**
 * Which rows a splice takes out stay where they stand: for each, the index of the row of its key the splice puts in, or
 * `GOES`. The most rows that keep their order relative to each other stay: the longest run of rows put in whose places
 * before rise (patience sorting, O(k log k) for the splice's k rows); a row that moved past them goes and comes back.
 */
function staying(splice, keys) {
    const { removed, inserted } = splice;
    const stays = new Int32Array(removed.length).fill(GOES);
    const outAt = new Map();
    for (let o = 0; o < removed.length; o++)
        outAt.set(keys.removed(splice, o), o);
    // Per row put in: its key's place before (or `GOES`), and the row before it in the best run it ends.
    const from = new Int32Array(inserted.length).fill(GOES);
    const previous = new Int32Array(inserted.length).fill(GOES);
    // `ends[n]`: the row put in that ends the best run of n + 1 rows found so far (the one whose place is lowest).
    const ends = [];
    for (let i = 0; i < inserted.length; i++) {
        const place = outAt.get(keys.inserted(splice, i));
        if (place === undefined)
            continue;
        from[i] = place;
        let low = 0;
        let high = ends.length;
        while (low < high) {
            const middle = (low + high) >> 1;
            if (from[ends[middle]] < place)
                low = middle + 1;
            else
                high = middle;
        }
        if (low > 0)
            previous[i] = ends[low - 1];
        ends[low] = i;
    }
    for (let i = ends.length === 0 ? GOES : ends[ends.length - 1]; i !== GOES; i = previous[i])
        stays[from[i]] = i;
    return stays;
}
//# sourceMappingURL=list-ops.js.map