// What a range's or a count's read keeps (slice 14 §3.3): what its last adopted run and a commit group's run not
// adopted yet kept for the skip test (`skip.ts`), the keys, pairs and bound of a range's rows, not the rows. A commit
// skip-tests it and, unless it skips, its read runs again. A list's window is the other keeper (`window.ts`).
import { RUN, UNCHANGED, } from "./read.js";
import { identity } from "./read-plan.js";
import { skips } from "./skip.js";
/**
 * What a range's or a count's read keeps for the skip test: what it kept of its last adopted run, and of a run a commit
 * group has not adopted yet (`tentative`: a later step of the group tests against it).
 */
export class Ranged {
    kind = "ranged";
    plan;
    #what;
    #filing;
    /** What it keeps of its last adopted run; `undefined` while loading or failed: such a read is never skipped. */
    #adopted;
    /** A step's run not adopted yet, with the backend transaction it ran in (a rolled-back group's is stale). */
    #tentative;
    constructor(plan, what, filing) {
        this.plan = plan;
        this.#what = what;
        this.#filing = filing;
    }
    /**
     * The keys of the rows a skip test of this read may compare against: its adopted run's, and a group's run not
     * adopted yet; `undefined` while some such run is no rows (loading, failed, a count): then no write can be ruled out.
     */
    kept() {
        const adopted = this.#adopted;
        const tentative = this.#tentative?.run;
        if (adopted?.kind !== "rows" || (tentative !== undefined && tentative.kind !== "rows"))
            return undefined;
        return tentative === undefined ? [adopted.keys] : [adopted.keys, tentative.result.kept.keys];
    }
    /**
     * What the skip test of a step in `transaction` compares against: the group's latest run, else the adopted one;
     * `undefined` while loading or failed.
     */
    latest(transaction) {
        const tentative = this.#tentative;
        if (tentative?.transaction !== transaction)
            return this.#adopted;
        return keptOf(tentative.run);
    }
    async fetch(reader, metrics) {
        const what = this.#what;
        if (what.kind === "count") {
            const { sql, params } = this.plan.count();
            const row = await reader.get(sql, ...params);
            return { kind: "count", count: row?.count ?? 0 };
        }
        // One row more than asked for: whether a further row exists, and where the range ends.
        const { sql, params } = this.plan.select({ ...what.range, limit: what.range.limit + 1 });
        const stored = await reader.all(sql, ...params);
        metrics.counter("chord.query.rows").add(stored.length);
        return { kind: "rows", result: this.#result(stored, what.range) };
    }
    /** Skip-tested (`skip.ts`): unchanged when the changes leave its result as it is, else it runs. */
    async refresh(changes, step, context) {
        return (await skips(this, changes, step, context)) ? UNCHANGED : RUN;
    }
    ran(transaction, run) {
        this.#tentative = { transaction, run };
        this.#filing.refile();
    }
    discard(run) {
        if (this.#tentative?.run !== run)
            return;
        this.#tentative = undefined;
        this.#filing.refile();
    }
    adopt(run) {
        if (this.#tentative?.run === run)
            this.#tentative = undefined;
        this.#adopted = keptOf(run);
        this.#filing.refile();
    }
    #result(stored, range) {
        const { plan } = this;
        const keyColumns = plan.query.table.key;
        const keys = new Set();
        const ids = keyColumns.length === 1 ? undefined : new Array(stored.length);
        // Made by the first use that pairs: a read of its own table alone (most reads) shares the empty map.
        let paired;
        for (const use of plan.uses) {
            if (use.role === "own" || use.pairs === undefined)
                continue;
            paired ??= new Map();
            paired.set(use, new Set());
        }
        for (let at = 0; at < stored.length; at++) {
            const row = stored[at];
            const id = identity(keyColumns, row);
            keys.add(id);
            if (ids !== undefined)
                ids[at] = id;
            if (paired !== undefined)
                for (const [use, values] of paired)
                    values.add(identity(use.pairs, row));
        }
        const more = stored.length > range.limit;
        const past = more ? plan.order.columns.map((name) => stored[range.limit][name]) : undefined;
        const kept = { kind: "rows", keys, paired: paired ?? NOTHING_PAIRED, range, past };
        return { rows: more ? stored.slice(0, range.limit) : stored, more, kept, ids };
    }
}
/** What a count keeps: nothing but that it has a result. */
const COUNTED = { kind: "count" };
/** What a read keeps of `run`: `undefined` for a failed one. */
function keptOf(run) {
    return run.kind === "rows" ? run.result.kept : run.kind === "count" ? COUNTED : undefined;
}
/** No use pairs with another table: the shared empty map. */
const NOTHING_PAIRED = new Map();
//# sourceMappingURL=ranged.js.map