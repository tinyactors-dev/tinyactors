// A job's `running` (§15): a JSON watchable of its unsettled runs, one entry per run in start order, tagged by phase.
// It is a source of its own (keyed state documents publish nothing): the job tells it each change in the commit step,
// and a frame carries exactly the ops of those changes, a run's state ops re-pathed under its entry.
import { ChordError } from "../data/index.js";
import { opAt } from "../delta/index.js";
import { Source } from "../state/internal.js";
const EMPTY = [];
/**
 * The list behind `running`. Every change copies the list (O(unsettled runs)) and, while it is watched, records its
 * ops; the batch delivers them as one frame. Unwatched, no op is built.
 */
export class Running extends Source {
    /** The job in errors. */
    #label;
    /** `undefined` once its object ended: reads throw `released`, and no ended run's args or state are kept. */
    #list = EMPTY;
    /** The ops of the current batch's changes, kept only while watched. */
    #ops = [];
    /** Whether the current batch listed this source for a frame. */
    #listed = false;
    constructor(batch, label) {
        super(batch);
        this.#label = label;
    }
    get value() {
        // A list of JSON entries, shared and never mutated once published.
        return this.#current();
    }
    /** Appends the entry of a new run. */
    add(entry) {
        const list = [...this.#current(), entry];
        this.#list = list;
        if (this.#mark())
            this.#ops.push(["p", [], list.length - 1, 0, [entry]]);
    }
    /** Replaces a run's entry `before` by `after` (its record changed). */
    replace(before, after) {
        const index = this.#replaced(before, after);
        if (this.#mark())
            this.#ops.push(["s", [index], after]);
    }
    /** Replaces a run's entry `before` by `after`, whose state document changed by `ops`. */
    stateChanged(before, after, ops) {
        const index = this.#replaced(before, after);
        if (this.#mark())
            for (const op of ops)
                this.#ops.push(opAt([index, "state"], op));
    }
    /** Removes a run's entry. */
    remove(entry) {
        const list = this.#current();
        const index = list.indexOf(entry);
        this.#list = list.toSpliced(index, 1);
        if (this.#mark())
            this.#ops.push(["p", [], index, 1, []]);
    }
    deliver(context) {
        const ops = this.#ops;
        this.#ops = [];
        this.#listed = false;
        this.publish(this.#current(), ops, false, context);
    }
    /** Its object ended: every watch ends, and the list goes. */
    end() {
        this.#list = undefined;
        this.#ops = [];
        this.endWatches();
    }
    #current() {
        if (this.#list === undefined) {
            throw new ChordError({ code: "released", reason: "ended", message: `${this.#label}: ended` });
        }
        return this.#list;
    }
    /** Copies the list with `after` in the place of `before`; returns that place. */
    #replaced(before, after) {
        const list = this.#current();
        const index = list.indexOf(before);
        this.#list = list.with(index, after);
        return index;
    }
    /**
     * Records that the list changed, in the batch running now: derives over it are marked; while watched it is listed
     * once per batch for a frame. Returns whether the change's ops are to be recorded (only while watched).
     */
    #mark() {
        if (!this.watched) {
            this.changed();
            return false;
        }
        if (!this.#listed) {
            this.#listed = true;
            this.changed();
        }
        return true;
    }
}
//# sourceMappingURL=running.js.map