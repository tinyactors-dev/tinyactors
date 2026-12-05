// One run of a job (§15, slice 6b §4.1): its record (id, version, key, args, phase, restarts, finish failures, abort
// mark, outcome), its current invocation (the fence of its seal token, its abort signal, the end an abort joins: one
// per invocation, as a persisted run is invoked again after a seal, R3), its `running` entry and the `Run` handle its
// callers wait on.
import { SealToken } from "../documents/internal.js";
/** One run: changed only by its job, inside its transactions' commit steps (records) and after them (actions). */
export class JobRun {
    id;
    /** The job version it was started with: it keeps it across reloads (slice 7b §8). */
    version;
    /** The fingerprint of its job version (a persisted run's record keeps it). */
    fingerprint;
    key;
    args;
    handle;
    /** Its args and outcome mapped forwards to the job's current version (once per run and version), when older. */
    mapped;
    /** A persisted run blocked for its version at its load: the phase its record had, resumed when unblocked. */
    blockedPhase;
    /** Its current invocation, from its reservation (or its start in memory) on; a later one replaces it. */
    invocation;
    phase;
    /** A persisted run's crashes in a row while running (D6); reset by a state change. */
    restarts = 0;
    /** Failed finishes in a row (stored for a persisted run, so they count across a crash). */
    finishFailures = 0;
    /** Set by `abort(id)` (stored for a persisted run, D7): a run not invoked yet ends `aborted` without `run`. */
    abortMarked = false;
    /** A persisted run cut off by a crash or a clean stop, to be resumed per its job's `resume` (no new start). */
    resuming = false;
    blocked;
    /**
     * The start's trace carrier, when the adapter propagates (stored for a persisted run): its run and finish spans are
     * children of it, in a new attempt and a new process too (a carrier, not the span: a settled span starts no
     * recorded children).
     */
    trace;
    /** What it ended with, once recorded (finishing and blocked). */
    outcome;
    /** Its entry in `running`, while its record exists; replaced when its record or state document changes. */
    entry;
    /** Its waiters: apart from the run, so a handle kept by a caller keeps only how the run settled. */
    #waiters = new Waiters();
    constructor(id, version, fingerprint, key, args, phase, trace) {
        this.id = id;
        this.version = version;
        this.fingerprint = fingerprint;
        this.key = key;
        this.args = args;
        this.phase = phase;
        this.trace = trace;
        const waiters = this.#waiters;
        this.handle = { id, outcome: (context) => waiters.wait(context) };
    }
    /**
     * Its `running` entry for its current record, `state` (the job's state document, `undefined` without one) and
     * `args` (mapped forwards for an older version): a pending or stopped run shows as `running` (it runs, or will run
     * again).
     */
    entryFor(state, args) {
        const { id, version, key, phase } = this;
        if (phase === "blocked")
            return { id, version, phase, reason: this.blocked };
        return {
            id,
            version,
            ...(key === undefined ? {} : { key }),
            args,
            ...(state === undefined ? {} : { state }),
            phase: phase === "finishing" ? "finishing" : "running",
        };
    }
    /** A new invocation, the current one from now on (a run marked aborted is never invoked: it ends without one). */
    begin() {
        const invocation = new Invocation();
        this.invocation = invocation;
        return invocation;
    }
    /** Whether its current invocation runs (or is reserved): it is not invoked again meanwhile. */
    get invoked() {
        return this.invocation?.state === "running";
    }
    /**
     * Resolves once its current invocation ended, at once when none runs (`abort` joins it; one a seal cut off is
     * fenced and is not waited for); `context` ends only the wait.
     */
    over(context) {
        const invocation = this.invocation;
        return invocation?.state === "running" ? invocation.over(context) : Promise.resolve();
    }
    /** Its waiters get the outcome. */
    resolve(outcome) {
        this.#waiters.settle({ kind: "done", outcome });
    }
    /** Its waiters get `error`. */
    reject(error) {
        this.#waiters.settle({ kind: "failed", error });
    }
}
/**
 * One invocation of a run's `run`: its fence (`ctx.state.change` admitted while it runs, under its own seal token,
 * which its attempt's seal fences), its abort signal and the waits for its end. Captured by its ctx and its settling,
 * so a replaced invocation never acts for its successor.
 */
export class Invocation {
    token = new SealToken();
    /** `run`'s abort signal: `abort(id)`, the attempt's seal, the object's end and `host.close` fire it. */
    abort = new AbortController();
    /** `running` from its reservation until `run` settled or a seal cut it off. */
    state = "running";
    #joins = new Joins();
    /** The fence closes: a change made later is refused. */
    settle() {
        this.state = "settled";
    }
    /** Nothing of it runs here any more (its `run` settled, or the object ended): every join resolves. */
    ended() {
        this.#joins.end();
    }
    /** Resolves once it ended; `context` ends only the wait. */
    over(context) {
        return this.#joins.wait(context);
    }
}
/** A run's waits for its outcome: each removed when its context aborts; late ones answered at once. */
class Waiters {
    /** How the run settled, once it did. */
    #settled;
    #waiting = new Set();
    /** The run settled (once): every wait gets it. */
    settle(settled) {
        if (this.#settled !== undefined)
            return;
        this.#settled = settled;
        for (const waiter of this.#waiting)
            waiter.settle(settled);
        this.#waiting.clear();
    }
    /** A wait for the outcome: at once once settled; otherwise until it settles or `context` aborts. */
    wait(context) {
        const settled = this.#settled;
        if (settled !== undefined)
            return answer(settled);
        const signal = context.abortSignal;
        if (signal?.aborted)
            return Promise.reject(signal.reason);
        const { promise, resolve, reject } = Promise.withResolvers();
        const abort = () => {
            this.#waiting.delete(waiter);
            reject(signal?.reason);
        };
        const waiter = {
            settle: (each) => {
                signal?.removeEventListener("abort", abort);
                if (each.kind === "done")
                    resolve(each.outcome);
                else
                    reject(each.error);
            },
        };
        this.#waiting.add(waiter);
        signal?.addEventListener("abort", abort, { once: true });
        return promise;
    }
}
/** A settled run's answer to a wait. */
function answer(settled) {
    return settled.kind === "done" ? Promise.resolve(settled.outcome) : Promise.reject(settled.error);
}
/** The waits for a run's invocation to be over: each removed when its context aborts, so a cancelled one keeps nothing. */
class Joins {
    #over = false;
    #waiting = new Set();
    /** The invocation is over (once): every wait resolves. */
    end() {
        if (this.#over)
            return;
        this.#over = true;
        for (const resolve of this.#waiting)
            resolve();
        this.#waiting.clear();
    }
    /** A wait: at once when over; otherwise until it is or `context` aborts (rejecting with its reason). */
    wait(context) {
        if (this.#over)
            return Promise.resolve();
        const signal = context.abortSignal;
        if (signal?.aborted)
            return Promise.reject(signal.reason);
        const { promise, resolve, reject } = Promise.withResolvers();
        const abort = () => {
            this.#waiting.delete(done);
            reject(signal?.reason);
        };
        const done = () => {
            signal?.removeEventListener("abort", abort);
            resolve();
        };
        this.#waiting.add(done);
        signal?.addEventListener("abort", abort, { once: true });
        return promise;
    }
}
//# sourceMappingURL=run.js.map