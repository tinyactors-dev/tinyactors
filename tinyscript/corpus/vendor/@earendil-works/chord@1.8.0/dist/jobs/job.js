// Jobs (§15), in memory: the handle `self.job` returns, one per attempt, over the job's records on its object. It
// holds the implementation and the invocations: `run` runs outside transactions, `finish` in one with the cleanup,
// both on the attempt that is live; the attempt's seal cuts its invocations off (slice 6a §1.3). Each phase of a run
// (its start's intent, its run, its finish) is a `chord.job` span, under the run's stored carrier or its starter's span.
import { withAbortSignal, withoutAbortSignal, withTelemetry } from "../context/index.js";
import { ChordError, isChordError, PluginError } from "../data/index.js";
import { sleep } from "../host/index.js";
import { CallContext, nextDelay, SpanCtx } from "../host/internal.js";
import { capped, chordSpans, ended, OpenSpan, parentOf, spanFailed, untraced } from "../telemetry.js";
/** Failed finishes in a row after which a run is blocked. */
const FINISH_ATTEMPTS = 5;
/**
 * A job as one attempt declares it: its implementation and the invocations and finishes running on the attempt. Starts
 * are taken while the attempt is live; the object's records keep the runs.
 */
export class Job {
    #records;
    /** The definition its attempt declared: its invocations get args in its version, whatever the records' is now. */
    #definition;
    #implementation;
    #owner;
    /** `declared` until the attempt is live (starts are refused), `sealed` once it is sealed. */
    #state = "declared";
    /** Runs whose `run` runs on this attempt. */
    #invocations = new Set();
    /** The seal's error and cut reason, once sealed: a reservation committing after it cuts its run off with them. */
    #sealed;
    /** Runs whose finish runs on this attempt. */
    #finishing = new Set();
    constructor(records, implementation, owner) {
        this.#records = records;
        // Its attempt's declaration redefined the records just before (`ChordObject.jobRecords`).
        this.#definition = records.definition;
        this.#implementation = implementation;
        this.#owner = owner;
    }
    get running() {
        // Its value is the list of entries `JobRun.entryFor` builds.
        return this.#records.running;
    }
    async start(args, context, options = {}) {
        const { documents, token } = this.#owner;
        const parent = context.telemetry;
        if (untraced(parent))
            return documents.tx((tx) => this.stage(tx, args, context, options), token, context);
        // The intent: the start's transaction, in its span (the run keeps it: its later phases are its children).
        const attributes = {
            "chord.host": this.#owner.host.spanHost,
            job: this.#definition.name,
            phase: "intent",
            object: capped(documents.label),
        };
        return chordSpans(parent)("chord.job", attributes, async (span) => {
            const traced = withTelemetry(span, context);
            try {
                const run = await documents.tx((tx) => this.stage(tx, args, traced, options), token, traced);
                span.setAttributes({ outcome: "ok", "job.id": run.id });
                return run;
            }
            catch (error) {
                span.setAttributes({ outcome: ended(span, "job_failed", error, context.abortSignal) });
                throw error;
            }
        });
    }
    outcome(id, context) {
        return this.#records.outcome(id, context);
    }
    abort(id, context) {
        return this.#records.abort(id, context);
    }
    /** A persisted job's runs, loaded once per object at its first activation (before it goes live). */
    load(context) {
        return this.#records.load(context);
    }
    /** The close writer of this job's runs, after the attempt's drain (slice 6b §4.2). */
    writeAtClose(context) {
        return this.#records.writeAtClose(context);
    }
    /** The attempt went live: starts are taken, and the records' waiting runs are invoked or finished here. */
    live() {
        if (this.#state !== "declared")
            return;
        this.#state = "live";
        this.#records.attach(this);
    }
    /**
     * Stages a run in `tx` (`start`, `tx.start`), in order: the args checked, dedupe by key (runs started earlier in
     * `tx` included), the concurrency check, then the record and the state document, created in the commit. The run
     * whose finish `tx` is counts for neither: `finish` may start the same job again, with the same key too. Returns
     * the run's handle at once; a start that only dedupes stages nothing.
     */
    stage(tx, args, context, options) {
        // Declaration policy: a handle belongs to its object (types cannot say whose transaction this is).
        if (tx.documents !== this.#owner.documents) {
            throw new Error(`${this.#owner.documents.label}: a transaction starts only its own object's jobs`);
        }
        if (this.#state === "sealed") {
            throw new ChordError({
                code: "released",
                reason: "ended",
                message: `${this.#records.name}: its attempt ended`,
            });
        }
        if (this.#state === "declared") {
            throw new ChordError({ code: "not_ready", message: `${this.#records.name}: its object is not live yet` });
        }
        return this.#records.stage(tx, args, context, options);
    }
    /**
     * The attempt is sealed with `error`: starts are refused, running invocations are cut off (their signals fire, in
     * memory they end `aborted` with `reason` and finish on the next live attempt, persisted ones are stopped and
     * resumed, R3), and the runs finishing here wait for it.
     */
    seal(error, reason) {
        if (this.#state === "sealed")
            return;
        this.#state = "sealed";
        this.#sealed = { error, reason };
        this.#records.detach(this, this.#finishing);
        this.#finishing.clear();
        // Their signals are remembered by the attempt's token first: a transaction a cut run had open is not reported.
        for (const run of this.#invocations) {
            this.#owner.token.endsWith(run.invocation.abort.signal);
            this.#records.cut(run, error, reason);
        }
        this.#invocations.clear();
    }
    /**
     * Runs `run` for a committed run (with its signal aborted already after an early abort); a persisted run's
     * reservation commits first (`running`: a crash from then on counts, D6). The reservation, the invocation and the
     * run's finish are one piece of work in the drain, admitted before plugin code runs: `run` may end its own object
     * before its first await.
     */
    invoke(run) {
        const invocation = run.begin();
        if (!this.#records.persisted || run.phase === "running") {
            this.#start(run, invocation);
            return;
        }
        const { documents, token, context } = this.#owner;
        const reserving = documents
            .tx((tx) => this.#records.reserve(tx, run), token, context)
            .then(() => {
            if (this.#state !== "sealed") {
                this.#start(run, invocation);
                return;
            }
            this.#records.cut(run, this.#sealed.error, this.#sealed.reason);
            // No `run` started: nothing else ends it, and an abort joined to it returns.
            invocation.ended();
        }, () => {
            invocation.settle();
            invocation.ended();
            // Refused because this attempt was sealed (at admission, or queued past the seal): the run is pending still,
            // for the next live attempt (this one is detached already). Any other failure (the store closed or failed,
            // the object ended) is not retried here: retrying on this attempt would only fail again.
            if (this.#state === "sealed")
                this.#records.requeue(run);
        });
        this.#owner.admit(reserving);
    }
    /**
     * Starts `invocation` of `run` on this attempt, in its run phase's span: its ctx and its settling act for this
     * invocation only.
     */
    #start(run, invocation) {
        const { context, caller, host } = this.#owner;
        const signal = invocation.abort.signal;
        const span = this.#phaseSpan(run, "run");
        const scope = withAbortSignal(signal, context);
        const ctx = new JobContext(span === undefined ? scope : withTelemetry(span.span, scope), caller, host, run.id, this.#stateOf(run, invocation));
        const work = Promise.withResolvers();
        this.#owner.admitRun(work.promise, () => ctx.settle());
        this.#invocations.add(run);
        const running = (async () => {
            try {
                // Its own version's args: a run started by old work during a restart runs on the old code (its definition).
                return await this.#implementation.run(this.#records.argsOf(run, this.#definition), ctx);
            }
            finally {
                // The fence closes as `run` settles: a change made later is refused.
                invocation.settle();
            }
        })();
        running
            .then((result) => this.#settled(run, invocation, ctx, { kind: "done", result }), (error) => this.#settled(run, invocation, ctx, this.#failed(run, invocation, error)))
            .finally(() => invocation.ended())
            .then(work.resolve);
        span?.endWhen(running, "job_failed", signal);
    }
    /**
     * The span of `run`'s phase `phase`, under its start's carrier (a persisted run resumed in a new attempt or process
     * too: the same trace; without one the adapter's root); none when nothing records.
     */
    #phaseSpan(run, phase) {
        const { host, documents } = this.#owner;
        const parent = parentOf(run.trace, host.telemetry);
        if (untraced(parent))
            return undefined;
        return new OpenSpan(parent, "chord.job", {
            "chord.host": host.spanHost,
            job: this.#definition.name,
            phase,
            object: capped(documents.label),
            "job.id": run.id,
        });
    }
    /**
     * Runs the finish of `run`, whose outcome is recorded: `finish` with the cleanup in one transaction under the
     * attempt's token, retried with backoff after a throw (reported), blocked after five in a row. The attempt's seal
     * stops it without a report or a count; the next live attempt finishes the run.
     */
    finish(run) {
        const work = this.#finish(run);
        this.#owner.admit(work);
    }
    /** How a throwing `run` ended: `aborted` after its invocation's signal fired, otherwise `threw` (reported). */
    #failed(run, invocation, error) {
        if (invocation.abort.signal.aborted)
            return { kind: "failed", error: { kind: "aborted", reason: "abort" } };
        this.#records.report({ kind: "job_failed", id: run.id, error });
        const thrown = isChordError(error) || error instanceof PluginError ? error : internal(error);
        return { kind: "failed", error: { kind: "threw", error: thrown } };
    }
    /**
     * `invocation` of `run` settled: its `ctx.get` references go; its outcome is recorded unless the attempt's seal cut
     * it off (which recorded its own, or stopped the run for a later invocation), then the run finishes here while this
     * attempt is live.
     */
    async #settled(run, invocation, ctx, ended) {
        ctx.settle();
        if (invocation.token.sealed || run.invocation !== invocation)
            return;
        this.#invocations.delete(run);
        this.#records.settled(run, ended);
    }
    /**
     * `run`'s finish phase in its span: each failed try a `chord.retry` event with its backoff; ends `ok`, `error`
     * (blocked) or `aborted` (the attempt's seal).
     */
    async #finish(run) {
        const span = this.#phaseSpan(run, "finish");
        const { context } = this.#owner;
        let outcome = "error";
        try {
            outcome = await this.#finishTries(run, span, span === undefined ? context : withTelemetry(span.span, context));
        }
        finally {
            span?.span.setAttributes({ outcome });
            span?.end();
        }
    }
    /** The tries of `run`'s finish under `context`, retried with backoff; how the phase ended. */
    async #finishTries(run, span, context) {
        const { documents, token, signal } = this.#owner;
        this.#finishing.add(run);
        let delay;
        try {
            for (;;) {
                try {
                    await documents.tx(async (tx) => {
                        const staging = this.#records.staging(tx);
                        staging.finishing = run;
                        await this.#implementation.finish?.(this.#records.outcomeOf(run, context), tx);
                        this.#records.change(tx, { kind: "delete", run });
                    }, token, context);
                    return "ok";
                }
                catch (error) {
                    if (this.#state === "sealed")
                        return "aborted";
                    this.#records.report({ kind: "job_finish_failed", id: run.id, error });
                    // The count is the run's (stored for a persisted job): failures count across a crash.
                    const finishFailures = run.finishFailures + 1;
                    if (finishFailures >= FINISH_ATTEMPTS) {
                        if (span !== undefined)
                            spanFailed(span.span, "job_failed", error);
                        await this.#records.record(run, { kind: "block", run, reason: "finish_failed" });
                        return "error";
                    }
                    await this.#records.record(run, { kind: "update", run, fields: { finishFailures } });
                    delay = nextDelay(delay);
                    span?.span.addEvent("chord.retry", { backoff: delay });
                    try {
                        await sleep(delay, withAbortSignal(signal, context));
                    }
                    catch {
                        return "aborted";
                    }
                }
            }
        }
        finally {
            this.#finishing.delete(run);
        }
    }
    /** `ctx.state` of `invocation` of `run`, when the job has a state: changes under its token while it runs. */
    #stateOf(run, invocation) {
        const records = this.#records;
        const states = records.states;
        if (states === undefined)
            return undefined;
        const { documents } = this.#owner;
        const refused = () => new ChordError({
            code: "released",
            reason: "settled",
            message: `${records.name}: run ${run.id} settled; its state is closed`,
        });
        return {
            get value() {
                const value = records.stateOf(run.id);
                if (value === undefined)
                    throw refused();
                return value;
            },
            change: (fn, context, options = {}) => {
                if (invocation.state !== "running")
                    return Promise.reject(refused());
                let persistence;
                try {
                    persistence = checkedPersistence(options.persistence, records.name);
                }
                catch (error) {
                    return Promise.reject(error);
                }
                // Never the abort signal: a run records its progress also after an abort.
                const unaborted = withoutAbortSignal(context);
                // A change resetting the restart count is stored at once: the reset must be durable (D8).
                const now = run.restarts === 0 ? persistence : IMMEDIATE;
                return documents.tx(async (tx) => {
                    const value = fn(await tx.draftSlot(states, run.id));
                    records.progressed(tx, run);
                    return value;
                }, invocation.token, unaborted, now);
            },
        };
    }
}
const IMMEDIATE = { kind: "immediate" };
/**
 * A state change's `persistence` (a trust boundary: plugin code): `immediate` when omitted; a deferred one's `withinMs`
 * a number from 0 (`Infinity` waits for the others), `invalid/args` otherwise.
 */
function checkedPersistence(persistence, what) {
    if (persistence === undefined || persistence.kind === "immediate")
        return IMMEDIATE;
    const { withinMs } = persistence;
    if (persistence.kind !== "deferred" ||
        (withinMs !== undefined && !(typeof withinMs === "number" && withinMs >= 0))) {
        throw new ChordError({
            code: "invalid",
            reason: "args",
            message: `${what}: persistence is immediate or deferred with withinMs >= 0`,
        });
    }
    return persistence;
}
/** A plugin's throw that is neither a ChordError nor a PluginError, as a run's outcome keeps it. */
function internal(error) {
    return new PluginError("internal", error instanceof Error ? error.message : String(error));
}
/** A run's ctx: the handler's ctx of its object, its id and, with a state, its state document. */
export class JobContext extends CallContext {
    jobId;
    constructor(context, caller, host, jobId, state) {
        super(context, caller, host);
        this.jobId = jobId;
        if (state !== undefined)
            this.state = state;
    }
    /** Its child under `span` (`ctx.trace`): a job's ctx still, its id and state kept. */
    traced(span) {
        return new JobSpanContext(this, span, this.jobId, this.state);
    }
}
/** A run's ctx under a child span (`ctx.trace`): its parent's members, its run's id and state. */
class JobSpanContext extends SpanCtx {
    jobId;
    constructor(parent, span, jobId, state) {
        super(parent, span);
        this.jobId = jobId;
        if (state !== undefined)
            this.state = state;
    }
    traced(span) {
        return new JobSpanContext(this, span, this.jobId, this.state);
    }
}
//# sourceMappingURL=job.js.map