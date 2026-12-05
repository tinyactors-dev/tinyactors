// Every list's lifecycle, one for both kinds: over a named query (`list.ts`) or an ordered member (`ordered-list.ts`),
// a list has a name and its pages (`first` rows each, or the whole list), its `more` requests, the end its object keeps
// across its attempts (none for a whole list), and one lifecycle: a failure of what it reads, a retirement (a gap until
// a successor reads), a pause (nobody follows it, D3), its attempt's end, the wait of a `more`. Each kind adds its
// windows and how a `more` is asked of them.
import { awaitWithContext } from "../context/index.js";
import { FramedSource } from "../state/internal.js";
import { ListRequests, sameRead, } from "./list-requests.js";
/** Nothing kept: a list before its first value, or paused. */
const NO_MEMORY = { kind: "none" };
/**
 * What every list has, over a named query (`List`) or an ordered member (`OrderedList`; one lifecycle shared by
 * both, so neither copies the other's rules): its name and pages, its `more` requests, the end its object keeps,
 * whether what it reads stopped serving, and its lifecycle (a failure of what it reads, a retirement, a pause, its
 * attempt's end, the wait of a `more`). Each kind keeps its windows (`closeWindows`), how it reads, and how a `more`
 * is asked of its windows (`ask`).
 */
export class ListLifecycle extends FramedSource {
    /** Its name in its object (`self.list(name, …)`). */
    name;
    /** Its pages: `first` rows each, or the whole list at once (no end, no `more`). */
    pages;
    /** Its `more` requests: what they were asked of, and what its windows took. */
    requests = new ListRequests();
    /**
     * Whether what it reads stopped serving (`retire`, a source's attempt ended) and no read replaced it since: it has no
     * window then, and a `more` is the next window's.
     */
    inGap = false;
    /** What its object keeps of it; set each time it shows rows. */
    #kept;
    /** Whether its attempt still serves (not sealed): a pause forgets the kept end only then (a successor reads it). */
    #serving;
    constructor(batch, owner, kept) {
        super(batch, owner);
        this.name = kept.name;
        this.pages = kept.pages;
        this.#kept = kept.memory;
        this.#serving = kept.serving;
        // A whole list keeps no end from its declaration, whatever happens after (no value yet, never followed, a
        // failed first read): an end paged code kept before it would otherwise reach a paged successor. Staging
        // declares no list, so a refused reload's old code keeps its end.
        if (kept.pages.kind === "whole")
            kept.memory.memory = NO_MEMORY;
    }
    /**
     * What it should read cannot be read (its arguments threw, its provider refused them or failed): a failed member with
     * its last rows. Its windows close: neither the previous target's nor a pending one may publish or heal the failure;
     * the next `read` does. The `more` calls waiting reject; their requests stay for a window of the same read.
     */
    fail(error, context) {
        if (this.detached)
            return;
        this.requests.failed(error);
        this.closeWindows();
        // A failure replaces a gap: a `more` from now on is the failed list's (design §11), not a successor's.
        this.inGap = false;
        this.batch.within(() => this.failWith(error), context);
    }
    /**
     * What it reads stopped serving (a facade on its path stopped, a source's attempt ended): it lets go of its windows
     * (and so of what they read) and keeps its value, its kept end and its requests; a `more` from now on is the next
     * window's, which reads from the kept end.
     */
    retire() {
        this.closeWindows();
        this.inGap = true;
    }
    /**
     * Nothing follows it (ERNDL-1242; list design D3, a list nobody follows has no window): its windows close, its requests
     * drop (waiting `more` calls answer `null`, and so do later ones: no gap is kept), its object keeps no end (it comes
     * back as a first page; a sealed attempt's list leaves the end to its successor) and its value goes.
     */
    pause() {
        if (this.detached)
            return;
        this.closeWindows();
        this.requests.ended();
        this.inGap = false;
        if (this.#serving())
            this.#kept.memory = NO_MEMORY;
        this.vacate();
    }
    /** Its attempt ended: its windows close, reads throw `error`, its watches end. */
    detach(error) {
        this.closeWindows();
        this.requests.ended();
        this.end(error);
    }
    /**
     * Asks for `first` rows more behind the end and resolves once the list shows them (or switched to another read, or
     * ended): each kind's `ask`. The caller's wait ends with `context`; the request goes on.
     */
    more(context) {
        return awaitWithContext(this.ask(context), context);
    }
    /**
     * The end its object kept, when it is a position of `read` (the same read: an end of one is a position of the
     * other). None for a whole list: it always opens whole, since an end kept by paged code before it (a reload from
     * `{ first }`) would cut it there.
     */
    keptFor(read) {
        if (this.pages.kind === "whole")
            return undefined;
        const memory = this.#kept.memory;
        return memory.kind !== "none" && sameRead(memory.read, read) ? memory : undefined;
    }
    keep(read, end) {
        if (this.pages.kind === "whole") {
            this.#kept.memory = NO_MEMORY;
            return;
        }
        const memory = this.#kept.memory;
        if (memory.kind === read.kind && memory.end === end && sameRead(memory.read, read))
            return;
        // The overloads pair a read with an end of its kind.
        this.#kept.memory = { kind: read.kind, read, end };
    }
}
//# sourceMappingURL=list-lifecycle.js.map