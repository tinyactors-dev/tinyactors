// The skip test (slice 14 §3.3): whether a commit's writes can have changed a read's result. A skip proves the
// result unchanged by the row before the write (the keys and matched values the read kept of its last run) and by
// the row after it (the probe: the read's own statement, limited to the rows the written row pairs with). There is no
// second evaluator: the database decides with the real condition.
import { chordMetrics } from "../telemetry.js";
import { identity } from "./read-plan.js";
/**
 * How many probes one read may ask in one step before it runs instead. A probe costs a few microseconds and a run
 * of a page a few hundred (`benchmarks.md`), so a transaction writing many rows (an import, a bulk `put`) must not
 * probe a read once per row: past this many, running it is cheaper than asking on.
 */
const PROBES_PER_READ = 8;
/**
 * Whether `changes` (the writes of one step, already applied) leave `read`'s result as it is: every change is
 * skipped for every use of its table by the read. A read without a result (loading, failed) is never skipped.
 */
export async function skips(read, changes, step, context) {
    const latest = read.latest(step.executor);
    if (latest === undefined)
        return false;
    const result = latest.kind === "rows" ? latest : undefined;
    const budget = { probes: PROBES_PER_READ };
    for (const change of changes) {
        for (const use of read.plan.uses) {
            if (use.table !== change.table)
                continue;
            if (!(await skipped(read, use, change, result, step, context, budget)))
                return false;
        }
    }
    return true;
}
/** One change against one use of its table (the table of slice 14 §3.3, row by row). */
async function skipped(read, use, change, result, step, context, budget) {
    // "Any": an `update` (a bulk one too) that assigns none of the columns the read depends on in that table.
    if (change.kind !== "put" && change.kind !== "delete" && !assigns(change, use.depends))
        return true;
    // A bulk write names no rows, and a count keeps none: nothing more can be proved.
    if (change.kind === "bulk" || result === undefined)
        return false;
    // Where the value before is unknown and matters, the read runs: a matched column outside the key may have been
    // re-pointed, and the rows it paired with before are unknown.
    if (!use.stable)
        return false;
    const fetched = use.role === "own" ? result.keys : result.paired.get(use);
    // Before: a fetched row the written row pairs with decided the result (unknown pairs count as one). Its identity
    // made from the written key itself: no list of its values unless a probe binds them.
    if (fetched === undefined || fetched.has(identity(use.pairedBy, change.key)))
        return false;
    // After. A row that was not in the result cannot enter it by leaving (its own delete, its partner's), nor by an
    // `update` of columns that decide neither membership nor position. An `exists` row's delete or update can bring
    // its own rows in (`not(exists(…))`): only the probe tells.
    if (use.role !== "exists" &&
        (change.kind === "delete" || (change.kind === "update" && !assigns(change, use.enters))))
        return true;
    if (!use.keyed || budget.probes-- === 0)
        return false;
    const values = use.pairedBy.map((name) => change.key[name]);
    return !(await probe(read, use.pairs, values, result, step, context));
}
/** Whether `change` may assign one of `columns`: a write that names none assigns every column (a put, a delete). */
function assigns(change, columns) {
    const { assigned } = change;
    if (assigned === undefined)
        return true;
    for (let at = 0; at < assigned.length; at++)
        if (columns.has(assigned[at]))
            return true;
    return false;
}
/** The probe: whether, after the step's writes, a row with `values` in `columns` is in the read's range. */
async function probe(read, columns, values, result, step, context) {
    chordMetrics(context.telemetry.metrics).counter("chord.query.probes").add(1);
    const { sql, params } = read.plan.probe(probed(result), columns, values);
    return (await step.get(sql, ...params)) !== undefined;
}
/** The range a probe of `kept` asks about: its read's own, ending at the row past its limit when there is one. */
function probed(kept) {
    const { range, past } = kept;
    return past === undefined ? { ...range, limit: 1 } : { ...range, through: past, limit: 1 };
}
//# sourceMappingURL=skip.js.map