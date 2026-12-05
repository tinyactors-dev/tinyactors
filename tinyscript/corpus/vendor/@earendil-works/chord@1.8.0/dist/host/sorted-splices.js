// The ops of an ordered source's change for a provider that recomputes its rows whole (ERNDL-1317, D232): a merge walk
// over the rows before and after, both in the member's order, giving top-level splices in ascending order (the path a
// list's window follows by its splices, `ordered-window.ts`).
import { sameKey } from "../contracts/internal.js";
import { sameJson } from "../data/internal.js";
/**
 * The ops that turn `before` into `after` (both sorted by `ordered`'s order), top-level splices `["p", [], at, removed,
 * rows]` in ascending order, O(before + after). A row of a key at the same place that is equal to its row before is
 * put back into `after` as `before`'s object (`after` is the caller's new array, handed over), so unchanged rows stay
 * the same objects and send nothing; one that changed is a splice of one row out and one in, which a list's window
 * sends as that row's own diff.
 */
export function sortedSplices(before, after, ordered) {
    const { data } = ordered;
    // Rows of an ordered member are JSON objects (its row is an `obj(...)`).
    const old = before;
    const now = after;
    const ops = [];
    let open;
    const close = () => {
        if (open !== undefined)
            ops.push(["p", [], open.at, open.removed, open.rows]);
        open = undefined;
    };
    let i = 0;
    let j = 0;
    while (i < old.length || j < now.length) {
        const a = old[i];
        const b = now[j];
        if (a !== undefined && b !== undefined && sameKey(data, a, b)) {
            // One key at both fronts: the row of its place, changed or not.
            if (a === b || sameJson(a, b)) {
                now[j] = a;
                close();
            }
            else {
                open ??= { at: j, removed: 0, rows: [] };
                open.removed++;
                open.rows.push(b);
            }
            i++;
            j++;
        }
        else if (b === undefined || (a !== undefined && ordered.compare(a, b) < 0)) {
            open ??= { at: j, removed: 0, rows: [] };
            open.removed++;
            i++;
        }
        else {
            open ??= { at: j, removed: 0, rows: [] };
            open.rows.push(b);
            j++;
        }
    }
    close();
    return ops;
}
//# sourceMappingURL=sorted-splices.js.map