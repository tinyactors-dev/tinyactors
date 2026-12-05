// Reads (slice 14 §3.2, §3.3): one statement the store keeps current. A read is registered with the store under
// every table it uses; a commit that writes one of them refreshes it in its step through its keeper: a range or a
// count is skip-tested and, unless it skips, run again (`ranged.ts`); a list's window follows the written rows
// (`window.ts`). What a read does with its rows is its sink's business (a live query's rows, a list's window, a count).
import { chordMetrics } from "../telemetry.js";
import { Ranged } from "./ranged.js";
import { Window } from "./window.js";
/** A run between commits, outside the queue. */
export const BETWEEN = { kind: "between" };
/** A refresh's two results that are no run: the changes cannot have changed the read; its read must run. */
export const UNCHANGED = { kind: "unchanged" };
export const RUN = { kind: "run" };
/**
 * A read registered with the store: its plan, what it reads, who takes its runs, and its keeper, which keeps what the
 * skip test needs (a range, a count) or a list's rows and progress (a window, which follows a commit's written rows).
 */
export class Read {
    plan;
    what;
    sink;
    /** Which registration of its open read it is. */
    registration;
    keeper;
    /** The commit index that files it by its kept keys, if one does. */
    #watcher;
    /**
     * A read of `plan`; `previous`, the registration it replaces (a binding changed), hands a window on what it was
     * asked and where it stood: a `more` asked before is not lost, a failed run after it heals at its end.
     */
    constructor(plan, what, sink, registration, previous) {
        this.plan = plan;
        this.what = what;
        this.sink = sink;
        this.registration = registration;
        this.keeper =
            what.kind === "window" ? new Window(plan, what, this, previous?.window) : new Ranged(plan, what, this);
    }
    /** Its window, for a list's window's read (its requests and loads, `open-query.ts`). */
    get window() {
        return this.keeper.kind === "window" ? this.keeper : undefined;
    }
    /** Tells `watcher` from now on whenever `kept` changes. */
    watchKept(watcher) {
        this.#watcher = watcher;
    }
    /** Its keeper's key views changed: the commit index files it again by them. */
    refile() {
        this.#watcher?.kept(this);
    }
    /** Keys entered its keeper's views. */
    keysEntered(keys) {
        this.#watcher?.keysEntered(this, keys);
    }
    /** Keys left its keeper's adopted view. */
    keysLeft(keys) {
        this.#watcher?.keysLeft(this, keys);
    }
    /** The keys the commit index files it by (`Keeper.kept`). */
    kept() {
        return this.keeper.kept();
    }
    /** Runs the read inside a commit step, after its writes: the run, or the failure; it never throws. */
    async run(step, context) {
        try {
            return await this.fetch(step, context, { kind: "step", transaction: step.executor });
        }
        catch (error) {
            return { kind: "failed", error };
        }
    }
    /**
     * One run on `reader`, counted where it happens, where `at` says; a backend error throws (the store's guarded read
     * takes it).
     */
    fetch(reader, context, at) {
        const metrics = chordMetrics(context.telemetry.metrics);
        metrics.counter("chord.query.runs").add(1);
        return this.keeper.fetch(reader, metrics, at);
    }
    /** What a commit step's `changes` make of it (its keeper's refresh): a run, unchanged, or that it must run. */
    refresh(changes, step, context) {
        return this.keeper.refresh(changes, step, context);
    }
    /** A step's run, kept for the later steps of its group until it is adopted. */
    ran(transaction, run) {
        this.keeper.ran(transaction, run);
    }
    /**
     * The step that ran `run` rolled back or was refused: its run goes (its rows and the keys the index filed by it),
     * unless a later step's run replaced it already.
     */
    discard(run) {
        this.keeper.discard(run);
    }
    /** Takes `run` as its state and hands it to the sink. */
    adopt(run) {
        this.keeper.adopt(run);
        this.sink.adopt(run, this);
    }
}
//# sourceMappingURL=read.js.map