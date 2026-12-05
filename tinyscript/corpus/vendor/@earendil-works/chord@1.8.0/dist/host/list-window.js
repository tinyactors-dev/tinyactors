// A list's window on one target (decision "A list is its query's rows through one end", ERNDL-1177): the open query
// of the list's named query and arguments, and its one read, a window (`store/window.ts`): the rows from the start of
// the order through the list's end, or all of them while it has none. A run is the window's rows after a commit or a
// load: read whole, or the rows before it changed by splices (`store/window-rows.ts`); `more` moves the end `first`
// rows on.
import { withAbortSignal } from "../context/index.js";
import { OpenQuery } from "../store/open-query.js";
import { identity } from "../store/read-plan.js";
import { outcomeOf } from "../store/window.js";
import { NO_ROWS } from "../store/window-rows.js";
/** The window of a list for one target (a query and its arguments). */
export class ListWindow {
    target;
    /** What it reads: the named query (by its list's reader's path), table, order and arguments. */
    read;
    /** How its splices tell their rows apart: by its table's key. */
    keys;
    #query;
    #pages;
    #owner;
    /**
     * Aborts its loads when it closes: a load of a window another one replaced (other arguments) that fails late is
     * no failure of the store (the guarded read takes an aborted read's error as the caller's).
     */
    #cancel = new AbortController();
    /** Its query's context under its own signal: what its loads run under. */
    #loads;
    #read;
    #rows;
    #end;
    #failure;
    constructor(site, target, read, pages, owner, context) {
        this.target = target;
        this.read = read;
        this.keys = new StoredKeys(target.spec.query.table.key);
        // Closed by its list, or under it when its provider retires: either way its loads end.
        const queryOwner = { rebound: () => owner.rebound(), closed: () => this.#cancel.abort() };
        this.#query = new OpenQuery(site, target.spec, "rows", queryOwner, context);
        this.#pages = pages;
        this.#owner = owner;
        this.#loads = withAbortSignal(this.#cancel.signal, context);
    }
    /** Its end, where the list would open again: `undefined` while it shows the whole order. */
    get end() {
        return this.#end;
    }
    /** Whether rows may follow what `rows` gives: it has an end. */
    get moreAfter() {
        return this.#end !== undefined;
    }
    /** Whether it has run. */
    get complete() {
        return this.#rows !== undefined;
    }
    /** Why its last run could not read it, until a run of it succeeds. */
    get failure() {
        return this.#failure;
    }
    /** Whether its query was closed under it: its provider's attempt ended. */
    get retired() {
        return this.#query.closed;
    }
    /** How many `more` requests its good runs took, those it was opened with included. */
    get took() {
        return this.#read?.took ?? 0;
    }
    /** The context its rows are decoded under: its query's. */
    get context() {
        return this.#query.context;
    }
    /** The loaded rows in order: its last run's own array. */
    rows() {
        return this.#rows ?? NO_ROWS;
    }
    /** Opens the window `from` a first page or a kept end, and resolves once its load settled. */
    async open(from) {
        const sink = { adopt: (run) => this.#adopt(run) };
        this.#read = this.#query.read({ kind: "window", pages: this.#pages, from }, sink);
        await this.#read.load(this.#loads);
    }
    /**
     * Asks for `first` rows behind the end: a load in the commit queue at the point it is asked takes the request
     * (`OpenRead.more`). Its list learns that it was taken from `took` once a run with it is adopted.
     */
    more() {
        this.#read?.more(this.#loads);
    }
    /** Its list failed (its calls rejected): the loads queued for them take nothing until it heals (`OpenRead`). */
    suspendLoads() {
        this.#read?.suspendLoads();
    }
    /** Its list shows a good value again: the loads a failure suspended read at their place. */
    resumeLoads() {
        this.#read?.resumeLoads();
    }
    /** Closes its query (no commit runs it again; its loads are aborted). */
    close() {
        this.#query.close();
    }
    #adopt(run) {
        const outcome = outcomeOf(run);
        if (outcome.kind === "window") {
            this.#rows = outcome.rows;
            this.#end = outcome.state.end;
            this.#failure = undefined;
        }
        else
            this.#failure = { error: outcome.error };
        // A request asked while this run read (a `more` asked of a window still opening): loaded after it. Queued before
        // the list takes the run, so a failure of its rows suspends that load too (`suspendLoads`).
        if (outcome.kind === "window")
            this.#read?.loadAsked(this.#loads);
        this.#owner.adopted(outcome.kind === "window" ? outcome.change : undefined);
    }
}
/** How a window's splices tell their rows apart: by the stored rows' keys, a run's identities when it made them. */
class StoredKeys {
    #key;
    constructor(key) {
        this.#key = key;
    }
    removed(splice, at) {
        return identity(this.#key, splice.removed[at]);
    }
    inserted(splice, at) {
        const { ids } = splice;
        return ids === undefined ? identity(this.#key, splice.inserted[at]) : ids[at];
    }
    /** A stored key's identity: the column itself for a key of one column, as the window's maps have it. */
    sameKey(splice) {
        return this.removed(splice, 0) === this.inserted(splice, 0);
    }
}
//# sourceMappingURL=list-window.js.map