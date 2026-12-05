// Parked attempts (dependency model §3, §7): the dependency check, what an attempt's declared dependencies (`self.get`
// references and `self.registry` values) say at one moment: all live, or what the parked attempt shows while one is not
// (`loading`, `failed { waiting }` naming the nearest blocker and the root cause, `failed { denied }` for a dependency
// an admission refused, or `broken` for a cycle, authority or an ended dependency), whether this host's first pass can
// count it (no blocker here still without its first outcome, decision (a)), and its first blocker; what a parked
// attempt does after one check (`Parking`); the loading of the keys a factory pinned; and the `parked_long` report of
// a long parking episode.
import { ChordError, isChordError } from "../data/index.js";
import { asChordError, waitingFor } from "../data/internal.js";
import { LOADING } from "./ref-state.js";
const LIVE = { kind: "live" };
/** Checks `dependencies` in declaration order (the first failed one is the one the attempt names). */
export function checkDependencies(dependencies) {
    let failed;
    let firstPass = true;
    let blocker;
    let loadingOn;
    let parked = false;
    for (const dependency of dependencies) {
        if (dependency.kind === "registry") {
            const { value } = dependency;
            const start = value.start();
            if (start.kind === "value" || start.last !== undefined)
                continue;
            const label = `registry ${value.name}`;
            failed ??= waitingOn(label, asChordError(start.error, label));
            blocker ??= { label, state: "failed" };
            parked = true;
            continue;
        }
        const { binding } = dependency;
        const state = binding.refState;
        switch (state.kind) {
            case "live":
                continue;
            case "ended":
                return { kind: "broken", error: state.error };
            case "failed": {
                const { error } = state.cause;
                parked = true;
                // Before `healsNever`: a denial's error is `forbidden`, and it heals when the dependency is admitted.
                if (state.cause.kind === "denied") {
                    failed ??= { kind: "failed", cause: state.cause, retryAt: undefined };
                    continue;
                }
                if (healsNever(error))
                    return { kind: "broken", error };
                failed ??= waitingOn(binding.label, error);
                blocker ??= { label: binding.label, state: "failed" };
                // Parked `waiting` on something here still in its first attempt: no first outcome yet (fix round 1).
                if (binding.target?.blocksFirstPass === true)
                    firstPass = false;
                continue;
            }
            case "loading":
                parked = true;
                loadingOn ??= binding.label;
                blocker ??= { label: binding.label, state: "loading" };
                if (binding.target?.blocksFirstPass === true)
                    firstPass = false;
        }
    }
    if (!parked)
        return LIVE;
    return { kind: "parked", shown: failed ?? LOADING, firstPass, blocker, loadingOn };
}
/**
 * Whether a dependency failed with `error` never heals by itself, so its dependent breaks too: a cycle
 * (`invalid/cycle`: it would wait on a ring) or authority (`forbidden`: an `authorize` that refused, M§3.6; only
 * `retry()` or a reload helps).
 */
function healsNever(error) {
    return (isChordError(error, "invalid") && error.reason === "cycle") || isChordError(error, "forbidden");
}
/**
 * What a reload reports for a parked attempt (slice 7b §4): its failure's cause, or for a blocker that is only
 * loading a `waiting` cause naming it.
 */
export function parkedCause(check) {
    const { shown } = check;
    if (shown.kind === "failed")
        return shown.cause;
    const label = check.loadingOn ?? "a dependency";
    return waitingFor(label, new ChordError({ code: "unavailable", message: `${label} is loading` }));
}
/** A parked attempt's state for a blocker `label` that failed with `error`. */
export function waitingOn(label, error) {
    return { kind: "failed", cause: waitingFor(label, error), retryAt: undefined };
}
/**
 * Loads the keys a factory (or an admission) pinned on `bindings`' keyed members (`at(key)`), each reference named
 * to `long` as the blocker while they load (`failed` when they failed); `undefined` once all are, else what the parked
 * attempt shows for the first that failed to load (`waiting` on its reference).
 */
export async function pinKeys(bindings, long, context) {
    for (const binding of bindings) {
        const { label } = binding;
        try {
            const pinning = binding.pinKeys(context);
            if (pinning === undefined)
                continue;
            long.blockedBy({ label, state: "loading" });
            await pinning;
        }
        catch (error) {
            long.blockedBy({ label, state: "failed" });
            return waitingOn(label, asChordError(error, label));
        }
    }
    return undefined;
}
/**
 * The `parked_long` report of one parking episode (dependency model §7, audit A11): once, when the attempt has been
 * parked longer than `readyTimeout`, whatever its blocker (a ring across hosts started at the same moment stays parked
 * so, and so does a long wait; nothing fails or retries). The clock and the report's `since` start when the episode
 * does (its pinned keys' loading included); the report names the blocker of the latest check. Its one timer runs until
 * the report or the episode's end (`stop`).
 */
export class ParkedLong {
    #since = Date.now();
    #timer;
    /** The blocker the latest check found. */
    #blocker;
    constructor(object) {
        this.#timer = setTimeout(() => {
            const blocker = this.#blocker;
            if (blocker === undefined)
                return;
            const { label, state } = blocker;
            object.host.report({
                kind: "parked_long",
                object: object.label,
                waitingFor: label,
                state,
                since: this.#since,
            });
        }, object.host.timeouts.ready);
    }
    /** What the latest check found blocking; none when it is parked on a denial alone (no report for one). */
    blockedBy(blocker) {
        this.#blocker = blocker;
    }
    /** The episode ended: no report from now on. */
    stop() {
        clearTimeout(this.#timer);
    }
}
//# sourceMappingURL=dependencies.js.map