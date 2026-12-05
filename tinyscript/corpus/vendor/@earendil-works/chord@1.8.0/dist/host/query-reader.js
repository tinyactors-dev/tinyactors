// Readers (slice 14 §3.2): what `self.liveQuery`, `self.count` and `self.list` have in common, over a named query or,
// for a list, a reference's ordered member (ERNDL-1317). A reader holds what it was given (a named query and its
// arguments as the factory gave them, a value or a watchable the arguments follow; an ordered member), opens once the
// provider is live, and reads again when the provider has another live instance or the arguments change: its member
// shows the previous value until the new read's first value is adopted.
import { invalid } from "../data/index.js";
import { asChordError, canonicalJsonOnly } from "../data/internal.js";
import { Derive, Source, valueless, } from "../state/internal.js";
import { FollowSource } from "./follow.js";
/** In a gap: the shared answer. */
export const IN_GAP = { kind: "gap" };
/**
 * One reader of an attempt: opened before the attempt goes live when something follows it then, closed at its end. It
 * opens its `reading` once the provider is live, and reads again whenever what it reads moves. Once its attempt arms
 * it (`arm`), it reads only while something follows its source (ERNDL-1242): resumed by the first follower, paused a
 * microtask after the last one went.
 */
export class Reader {
    #given;
    #reading;
    /** Tells its attempt, waiting on it, that what it reads moved before it could read anything. */
    #wake;
    #state = "declared";
    /** Its attempt's (or admission's) context, from its first `open` or `arm`: its reads run under it. */
    #context;
    constructor(given, reading, wake) {
        this.#given = given;
        this.#reading = reading;
        this.#wake = wake;
    }
    /** The source that changes when the reader gets a value. */
    get source() {
        return this.#reading;
    }
    /** The source its arguments follow; `undefined` for arguments given as a value. */
    get argumentsSource() {
        return this.#given.argumentsSource;
    }
    /**
     * Whether something follows its source as its attempt (under `context`) opens its readers: then it is opening, and
     * follows its arguments' source at once (a reader declared before it, which its arguments read, is followed through
     * them before it opens).
     */
    wanted(context) {
        if (this.#reading.followers === 0)
            return false;
        this.#begin(context);
        return true;
    }
    /**
     * Opens the read (the provider is live: its attempt's dependencies are), under `context` (its attempt's or
     * admission's), and resolves once its first run settled. Called again while its attempt waits on it: a reader with a
     * value is ready, one that never read tries again, one whose run failed waits for its next good run.
     */
    async open(context) {
        if (this.#state === "declared")
            this.#begin(context);
        else if (this.#state === "paused")
            this.#reopen();
        if (this.#state === "opening") {
            const target = this.#given.opening(context);
            if (target.kind !== "target")
                return target;
            this.#state = "reading";
            await this.#reading.read(target.target, context);
        }
        const source = this.#reading;
        if (source.ready)
            return { kind: "ready" };
        const failure = source.failure;
        return failure === undefined ? { kind: "loading" } : { kind: "waiting", error: failure.error };
    }
    /**
     * Its attempt went past its readers' step (under `context`, its attempt's): from now on it reads only while something
     * follows its source, starting now if something does.
     */
    arm(context) {
        if (this.#state === "declared") {
            this.#context = context;
            this.#given.follow(this);
            this.#state = "paused";
        }
        else if (this.#state === "opening") {
            // Wanted, and nothing follows it any more (its attempt took it as done): it tries again when followed.
            this.#state = "waiting";
        }
        this.#reading.arm(this);
    }
    /**
     * Something follows it (checked a microtask after its followers changed): a paused reader follows its arguments'
     * source and reads what its query targets now (a failure of that is its member's, and it waits for a move);
     * arguments that read a followed member with no value yet (a list's rows that it names) are waited for: their first
     * value moves it, and it reads then.
     */
    resume() {
        if (this.#state !== "paused")
            return;
        this.#given.demand();
        this.#tryRead();
    }
    /**
     * Nothing follows it any more: from reading or waiting (once armed), or opening (its attempt's reader step let go of
     * it), it pauses, its read stops and its source lets go of its value or failure, its arguments are neither followed
     * nor computed.
     */
    pause() {
        const state = this.#state;
        if (state !== "reading" && state !== "waiting" && state !== "opening")
            return;
        this.#state = "paused";
        this.#given.undemand();
        this.#reading.pause();
    }
    /** Its attempt ended: no commit runs its reads again, its member's reads throw `error`. */
    close(error) {
        const state = this.#state;
        this.#state = "closed";
        if (state === "opening" || state === "reading" || state === "waiting")
            this.#given.undemand();
        this.#given.release();
        this.#reading.detach(error);
    }
    /**
     * Its attempt opens it again (something follows it again while its reader step runs, after a pause there): it follows
     * its arguments' source again, and reads what it targets then.
     */
    #reopen() {
        this.#given.demand();
        this.#state = "opening";
    }
    /** It opens under `context`: it follows what it reads, and its arguments' source. */
    #begin(context) {
        this.#context = context;
        this.#given.follow(this);
        this.#given.demand();
        this.#state = "opening";
    }
    /**
     * Reads what its query targets once it can, else it waits (a move tries again): arguments that read a followed
     * member with no value yet, and a path not bound yet (by its state, D125), are waited for; a failed path, refused
     * arguments and a builder that throws (whatever its error's code) fail its member.
     */
    #tryRead() {
        const context = this.#context;
        const target = this.#given.argumentsPending() ? undefined : this.#targetNow(context);
        if (target === undefined) {
            this.#state = "waiting";
            return;
        }
        this.#state = "reading";
        // A failure of the run is the member's (a failed member); nothing awaits it.
        void this.#reading.read(target, context);
    }
    /** What it reads stopped serving: reading, it keeps its last value until what it reads moves again. */
    gone() {
        if (this.#state === "reading")
            this.#reading.retire();
    }
    /**
     * What it reads moved. Reading, the new read replaces the current one once its first run is adopted; opening, its
     * attempt waits on it and tries again; waiting, it tries to read; paused, nothing reads (its next resume reads what
     * it targets then). While reading, a path not bound yet (resolving it finds an object or reference on it loading,
     * by its state: D125) is a gap, no failure: it keeps its last value and its requests and reads at the next move,
     * which that object's going live tells. A failed or ended provider or reference on the path (whatever its error's
     * code), refused arguments and a builder that throws fail it.
     */
    moved() {
        switch (this.#state) {
            case "opening":
                this.#wake();
                return;
            case "waiting":
                this.#tryRead();
                return;
            case "reading":
                this.#reread();
                return;
        }
    }
    /** Reading, it reads what its query targets now (`moved`); in a gap it keeps its last value (`retire`). */
    #reread() {
        const context = this.#context;
        const now = this.#given.now(context);
        if (now.kind === "gap")
            this.#reading.retire();
        else if (now.kind === "failed")
            this.#reading.fail(now.error, context);
        // A failure of the read is the member's (a failed member with its last value); nothing awaits it.
        else
            void this.#reading.read(now.target, context);
    }
    /**
     * What it targets now, by its path's resolution (D125): `undefined` while the path is not bound yet (no failure),
     * and once its member was failed with a failed path's error, refused arguments or a builder's throw (whatever that
     * error's code).
     */
    #targetNow(context) {
        const now = this.#given.now(context);
        if (now.kind === "target")
            return now.target;
        if (now.kind === "failed")
            this.#reading.fail(now.error, context);
        return undefined;
    }
}
/**
 * A named query with the arguments a factory gave it: what it reads now (`target`), and a call whenever that changes
 * (another live instance of the provider, a facade member moving or stopping on its path, other arguments by
 * canonical JSON, while its reader reads), made after the batch that changed it.
 */
export class GivenQuery {
    handle;
    #args;
    #batch;
    /** The canonical JSON of the arguments read last; `undefined` before the first read and after a failed one. */
    #read;
    /** Its reader, while it follows (it is its own follower of the handle: no closure per reader). */
    #follower;
    /** The arguments' source while its reader reads (followed and compared: `demand`). */
    #source;
    /** Set from an invalidation until the batch's flush compares the arguments. */
    #checking = false;
    constructor(handle, args, batch) {
        this.handle = handle;
        this.#args = args;
        this.#batch = batch;
    }
    /** The source the arguments follow; `undefined` for arguments given as a value. */
    get argumentsSource() {
        const args = this.#args;
        return args.kind === "following" ? args.source : undefined;
    }
    /**
     * What an opening reader reads, decided by where it stops: a path not bound yet or failed (its resolution's state,
     * D125) is waited for; arguments that read a followed member with no value yet are loading (that member, followed
     * through them, has begun loading: its first value moves the reader, which wakes its attempt); arguments that cannot
     * be computed are decided by where their failure comes from (`openingFailure`), never by its class; a builder that
     * throws, or arguments the provider refuses, break it whatever the error's code.
     */
    opening(context) {
        const resolved = this.handle.resolve();
        if (resolved.kind !== "query")
            return { kind: "waiting", error: resolved.error };
        if (this.argumentsPending())
            return { kind: "loading" };
        let args;
        try {
            args = this.readArguments();
        }
        catch (error) {
            return this.openingFailure(error);
        }
        try {
            return { kind: "target", target: this.targetAt(resolved.query, args, context) };
        }
        catch (error) {
            return { kind: "broken", error };
        }
    }
    /**
     * What it targets now, by its path's resolution (D125): a gap while the path is not bound yet (no failure); a failed
     * path, refused arguments and a builder's throw are failures (whatever that error's code).
     */
    now(context) {
        const resolved = this.handle.resolve();
        if (resolved.kind === "loading")
            return IN_GAP;
        if (resolved.kind === "failed")
            return resolved;
        try {
            return { kind: "target", target: this.targetOf(resolved.query, context) };
        }
        catch (error) {
            return { kind: "failed", error };
        }
    }
    /**
     * What reading the provider's declaration `provided` reads for the arguments' value: the arguments checked and the
     * builder run (its errors and refused arguments throw).
     */
    targetOf(provided, context) {
        return this.targetAt(provided, this.readArguments(), context);
    }
    /**
     * The arguments' value for a read (`#value`), the arguments read last forgotten first: a read that fails here or in
     * `targetAt` leaves nothing read, so the same arguments coming back are a move.
     */
    readArguments() {
        this.#read = undefined;
        return this.#value();
    }
    /**
     * How opening ends when computing the arguments threw `error`, decided by where it comes from (`failureOrigin`),
     * never by its class: a dependency's failure (a reference's member, an earlier read, a registry value) is waited
     * for, and the arguments move once it heals; a derive's compute is the reader's own code and breaks it; so does a
     * followed source read before it attached. A reader opens before its attempt's natives and followed sources (an
     * attempt waiting on a read holds none), so arguments computed from one would get no value while the attempt waits:
     * refused as `invalid`, naming the rule.
     */
    openingFailure(error) {
        const args = this.#args;
        // Arguments given as a value cannot throw: only a source's failure gets here.
        const origin = args.kind === "following" ? failureOrigin(args.source) : "compute";
        switch (origin) {
            case "dependency":
                return { kind: "waiting", error };
            case "compute":
                return { kind: "broken", error };
            case "unattached": {
                const rule = "a reader's arguments read references, registries, writables and earlier reads";
                const read = asChordError(error, this.handle.label).message;
                const message = `query "${this.handle.label}": ${rule}, not a followed source or a native (${read})`;
                return { kind: "broken", error: invalid("args", message) };
            }
        }
    }
    /**
     * What reading `provided` reads for arguments `args` (as `readArguments` gave them): the arguments checked and the
     * builder run (its errors and refused arguments throw, nothing read then).
     */
    targetAt(provided, args, context) {
        const target = provided.target(args, context);
        this.#read = target.sharing.args;
        return target;
    }
    /**
     * Whether the arguments read a followed member that has no value yet (ERNDL-1242): they move once it has one, and
     * nothing is read meanwhile.
     */
    argumentsPending() {
        const args = this.#args;
        if (args.kind !== "following" || !(args.source instanceof Source) || !valueless(args.source))
            return false;
        // Nothing read: their first value is a move, whatever was read before a pause.
        this.#read = undefined;
        return true;
    }
    /**
     * Tells `follower` from now on whenever `target` would read something else or nothing, until `release`; the
     * arguments' changes only while its reader reads (`demand`).
     */
    follow(follower) {
        this.#follower = follower;
        this.handle.follow(this);
    }
    /**
     * Its reader reads, or is about to (ERNDL-1242): the arguments' source is followed meanwhile (a paused reader
     * behind the arguments runs too), and its changes are compared.
     */
    demand() {
        const args = this.#args;
        // A constant never changes: only a source is followed.
        if (args.kind !== "following" || !(args.source instanceof Source))
            return;
        this.#source = args.source;
        args.source.dependents.add(this);
        args.source.follow();
    }
    /**
     * Its reader paused or ended: the arguments' source is neither followed nor compared, and the arguments read last
     * are forgotten (its next read computes them anew).
     */
    undemand() {
        const source = this.#source;
        // Memory only: the next read sets it anew (`targetOf`), and nothing compares while paused.
        this.#read = undefined;
        if (source === undefined)
            return;
        this.#source = undefined;
        source.dependents.delete(this);
        source.unfollow();
    }
    release() {
        this.handle.unfollow(this);
        this.#follower = undefined;
    }
    /** What its handle's reference reads changed: its reader reads again, or keeps its value, when it concerns it. */
    queriesChanged(change) {
        if (!this.handle.concerns(change))
            return;
        if (change.kind === "gone")
            this.#follower?.gone();
        else
            this.#follower?.moved();
    }
    /** The arguments' source changed in the current batch: compared once the batch delivered (no compute here). */
    invalidate() {
        if (this.#checking)
            return;
        this.#checking = true;
        this.#batch.flushing((context) => {
            this.#checking = false;
            // Its reader paused since: nothing compares its arguments (its resume computes them anew).
            if (this.#source === undefined)
                return;
            let now;
            try {
                now = canonicalJsonOnly(this.#value(), context);
            }
            catch {
                // Arguments that cannot be computed, or are no JSON: the reader tries to read and shows that failure.
                now = undefined;
            }
            if (now === undefined || now !== this.#read)
                this.#follower?.moved();
        });
    }
    sourceRetired() { }
    /** The arguments' value; a failure to compute them throws as it is (an opening reader asks where it comes from). */
    #value() {
        const args = this.#args;
        return args.kind === "fixed" ? args.value : args.source.value;
    }
}
/**
 * Follows a failure of `source` back to where it began: a derive passes on its first source (in order) that throws
 * when read, as its compute read them, and threw itself when none does. Asked only when the arguments failed.
 */
function failureOrigin(source) {
    for (let at = source;;) {
        if (at instanceof FollowSource)
            return "unattached";
        if (!(at instanceof Derive))
            return "dependency";
        const failing = at.sources.find(throwsOnRead);
        if (failing === undefined)
            return "compute";
        at = failing;
    }
}
/** Whether reading `source` throws now (what a derive over it met). */
function throwsOnRead(source) {
    try {
        void source.value;
        return false;
    }
    catch {
        return true;
    }
}
//# sourceMappingURL=query-reader.js.map