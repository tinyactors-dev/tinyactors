// A persisted run's record (slice 6b §4.1, D5): the document each unsettled run of a persisted job keeps in its
// object's store (namespace `chord.jobs`, kind the job name, key the run id), and the conversion of an outcome to and
// from it. Errors are stored in the wire error format, so a `PluginError`'s code, message and details survive.
import { errorFromWire, wireError } from "../link/internal.js";
/**
 * The record documents' version and fingerprint (Chord's own documents: no definition, no `migrate`; a new record
 * shape raises the version).
 */
export const RUN_RECORD = { version: 1, fingerprint: "chord.job-run.1" };
/** `run`'s record as stored with `fields` changed (its own version and fingerprint). */
export function storedRun(run, fields = {}) {
    const { version, fingerprint, args, key, trace } = run;
    const { phase, restarts, finishFailures, abortMarked, blocked, outcome } = { ...pick(run), ...fields };
    return {
        version,
        fingerprint,
        args,
        ...(key === undefined ? {} : { key }),
        ...(trace === undefined ? {} : { trace }),
        phase,
        restarts,
        finishFailures,
        ...(abortMarked ? { abort: true } : {}),
        ...(blocked === undefined ? {} : { blocked }),
        ...(outcome === undefined ? {} : { outcome: storedOutcome(outcome) }),
    };
}
/** The fields of `run` a record stores that change. */
function pick(run) {
    const { phase, restarts, finishFailures, blocked, outcome } = run;
    return { phase, restarts, finishFailures, ...(run.abortMarked ? { abortMarked: true } : {}), blocked, outcome };
}
/** An outcome as stored: a result as it is (JSON: persisted jobs refuse `bytes()`), an error in the wire format. */
function storedOutcome(outcome) {
    if (outcome.kind === "done")
        return { kind: "done", result: outcome.result };
    return { kind: "failed", error: storedError(outcome.error) };
}
function storedError(error) {
    return error.kind === "threw" ? { kind: "threw", error: wireError(error.error) } : error;
}
/** The outcome a stored one stands for, rebuilt as the in-memory one (`id`, `args` and `state` from the run). */
export function outcomeOf(stored, id, args, state) {
    if (stored.kind === "done")
        return { id, args, state, kind: "done", result: stored.result };
    const { error } = stored;
    const rebuilt = error.kind === "threw" ? { kind: "threw", error: errorFromWire(error.error) } : error;
    return { id, args, state, kind: "failed", error: rebuilt };
}
/** A stored record as Chord wrote it (the record definition's value, a JSON object). */
export function recordOf(value) {
    // Chord's own document: `storedRun` wrote it.
    return value;
}
//# sourceMappingURL=stored.js.map