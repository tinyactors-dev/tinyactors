// Failure causes: transient (the object's own effect failed: retry later), broken (its own code, a cycle or authority:
// retry by hand), waiting (not its fault: no provider, no fitting version, a dependency that failed; woken by an
// event) or denied (an admission refused the caller: woken by the decision). The failing stage decides, never the
// error code.
import { asChordError, ChordError } from "./errors.js";
/** Marks an open's failure as broken (bad configuration): `throw broken(error)`. */
export function broken(cause) {
    return new BrokenOpen(cause);
}
/** The cause of a value thrown by an open: broken when it came from `broken()`, transient otherwise. */
export function openFailure(thrown, label) {
    if (thrown instanceof BrokenOpen)
        return { kind: "broken", error: asChordError(thrown.cause, label) };
    return { kind: "transient", error: asChordError(thrown, label) };
}
/** The longest message a `waiting` cause of a dependent carries (telemetry's rule for error messages). */
const MESSAGE_LIMIT = 500;
/** How a dependent's message names its blocker: the nearest one first. */
const PREFIX = "waiting for ";
/** The separator after a blocker's label. */
const SEPARATOR = ": ";
/** The marker of a clipped label or root. */
const CLIPPED = "…";
/** The most of the 500 characters the root cause takes when both are long: the nearest blocker keeps the rest. */
const ROOT_LIMIT = 320;
/**
 * The `waiting` cause of a dependent parked on `blocker`, which failed with `error`: `unavailable`, its message always
 * "waiting for <blocker>: <root cause>" (the root found through any "waiting for …: " of `error`'s message), so a ring
 * of waiting attempts passing causes round reaches the same message after one round; within 500 characters, the
 * label clipped first, the root only past its share. `error` is its cause.
 */
export function waitingFor(blocker, error) {
    let root = rootMessage(error.message);
    let label = blocker;
    const room = MESSAGE_LIMIT - PREFIX.length - SEPARATOR.length;
    if (label.length + root.length > room) {
        const rootRoom = Math.max(ROOT_LIMIT, room - label.length);
        if (root.length > rootRoom)
            root = clipped(root, rootRoom);
        if (label.length + root.length > room)
            label = clipped(label, room - root.length);
    }
    const message = `${PREFIX}${label}${SEPARATOR}${root}`;
    // A version refusal, here or along the chain, keeps its reason: it heals with another host's reload.
    const version = error.code === "contract_mismatch" || (error.code === "unavailable" && error.reason === "version");
    const init = version
        ? { code: "unavailable", reason: "version", message }
        : { code: "unavailable", message };
    return { kind: "waiting", error: new ChordError(init, { cause: error }) };
}
/** `text` within `length` characters, clipped with "…" when longer. */
function clipped(text, length) {
    return text.length <= length ? text : `${text.slice(0, length - CLIPPED.length)}${CLIPPED}`;
}
/** The root cause in a "waiting for X: root" message: past every leading "waiting for …: ". */
function rootMessage(message) {
    let rest = message;
    while (rest.startsWith(PREFIX)) {
        const end = rest.indexOf(SEPARATOR, PREFIX.length);
        if (end < 0)
            break;
        rest = rest.slice(end + SEPARATOR.length);
    }
    return rest;
}
/**
 * Whether two failure causes say the same (a wake compares causes by value): kind, code, reason, message and details (a
 * denial's message for the person, slice 15 §2, is one).
 */
export function sameCause(a, b) {
    const { error: left } = a;
    const { error: right } = b;
    return (a.kind === b.kind &&
        left.code === right.code &&
        left.reason === right.reason &&
        left.message === right.message &&
        // Details are rare and small (JSON): compared only when there are some.
        (left.details === right.details || JSON.stringify(left.details) === JSON.stringify(right.details)));
}
class BrokenOpen extends Error {
    constructor(cause) {
        super(cause instanceof Error ? cause.message : String(cause), { cause });
        this.name = "BrokenOpen";
    }
}
//# sourceMappingURL=failure.js.map