// ChordError: Chord's one error type, its codes and reasons (link protocol) and its wire form; and PluginError, what a
// plugin throws to give its callers a code of its own.
/**
 * The link protocol's version, announced in `hello`: a peer of another version is refused at its hello. Changing a
 * message, a wire format, what an index means or the error table below (adding or moving a code or reason) bumps it.
 * 4 since D149 (D181: a `bound`'s `granted` indexes a version's ticks and the members they give), 3 since ERNDL-1242
 * (the `follow` message, `hold.follows`, `state` entries' `fresh`).
 */
export const PROTOCOL_VERSION = 4;
/** Every code with the reasons it may carry. `invalid` requires a reason; every other code may omit it. */
export const CHORD_ERROR_REASONS = {
    invalid: ["args", "params", "member", "host_address", "reentrant", "read_after_bulk", "cycle"],
    contract_mismatch: ["updating"],
    forbidden: ["revoked"],
    gone: [],
    not_ready: [],
    // No reason: released by its holder. `ended`: its object ended; `closed`: its host, store or native closed;
    // `settled`: used after the call or run it belonged to settled; `version`: an old handle after a migration;
    // `discarded`: a transaction cut at the seal.
    released: ["ended", "closed", "settled", "version", "discarded"],
    too_large: ["part"],
    // `undeclared`: a registry no plugin serves on this host; `version`: waiting for a dependency refused for its version
    // (it heals with another host's reload); `reload_cycle`: old work waiting on its own drain during a reload.
    unavailable: ["locked", "park_timeout", "busy", "storage_failed", "undeclared", "version", "reload_cycle"],
    aborted: [],
};
class ChordErrorClass extends Error {
    code;
    reason;
    details;
    constructor(init, options) {
        super(init.message, options);
        this.name = "ChordError";
        this.code = init.code;
        this.reason = init.reason;
        this.details = init.details;
    }
    /** The wire form; stack and cause never cross a link. */
    toJSON() {
        const { code, reason, message, details } = this;
        // The fields were copied from a ChordErrorJson, so the pairing holds.
        return {
            code,
            ...(reason === undefined ? {} : { reason }),
            message,
            ...(details === undefined ? {} : { details }),
        };
    }
}
/**
 * Creates a ChordError: `new ChordError({ code: "invalid", reason: "args", message })`. A class cannot declare its
 * instances as a tagged union; this constructor signature does.
 */
export const ChordError = ChordErrorClass;
/**
 * A ChordError made where something ends (an object, a reference, a hold, a link) to reject whoever still waits on
 * it, often nobody: made without a stack. Its stack would name Chord's code that ended the thing, never the caller
 * the error reaches, and capturing and formatting it was a quarter of the time an object's rebuild takes.
 */
export function stackless(init) {
    const limit = frames.stackTraceLimit;
    frames.stackTraceLimit = 0;
    try {
        return new ChordError(init);
    }
    finally {
        frames.stackTraceLimit = limit;
    }
}
/** V8's count of frames a new error captures (Node, workerd, Chrome); another engine ignores it and captures as ever. */
const frames = Error;
/** Whether `error` is a ChordError, optionally with the given code. */
export function isChordError(error, code) {
    return error instanceof ChordError && (code === undefined || error.code === code);
}
/**
 * An error a plugin throws for its callers: its own `code`, a message and JSON `details`. Only these cross a link
 * (never a stack or a cause); a consumer rethrows it as a PluginError.
 */
export class PluginError extends Error {
    code;
    details;
    constructor(code, message, details) {
        super(message);
        this.name = "PluginError";
        this.code = code;
        this.details = details;
    }
}
/** An `invalid` error with the given reason: a plugin throws it for arguments or params it refuses. */
export function invalid(reason, message, details) {
    // The constructor's return type cannot narrow on its argument.
    return new ChordError({ code: "invalid", reason, message, details });
}
/**
 * A `forbidden` error without a reason: what a plugin or an `authorize` throws for a principal it refuses (`revoked` is
 * Chord's own, for a revoked authority).
 */
export function forbidden(message, details) {
    // The constructor's return type cannot narrow on its argument.
    return new ChordError({ code: "forbidden", message, details });
}
/** `error` itself when it is a ChordError, otherwise an `unavailable` error naming `label`, with `error` as cause. */
export function asChordError(error, label) {
    if (isChordError(error))
        return error;
    const message = error instanceof Error ? error.message : String(error);
    return new ChordError({ code: "unavailable", message: `${label}: ${message}` }, { cause: error });
}
/**
 * Rebuilds a ChordError from a link. Checks the envelope only: a known code, a reason allowed for it (required for
 * `invalid`), a string message, no other keys. `details` is kept by reference.
 */
export function chordErrorFromJson(raw) {
    // Trust boundary: `raw` is fresh JSON from the link decoder.
    if (typeof raw !== "object" || raw === null || Array.isArray(raw))
        throw envelopeError("not an object");
    const json = raw;
    for (const key of Object.keys(json))
        if (!ENVELOPE_KEYS.has(key))
            throw envelopeError(`unknown key "${key}"`);
    const { code, reason, message } = json;
    if (typeof code !== "string" || !Object.hasOwn(CHORD_ERROR_REASONS, code))
        throw envelopeError("unknown code");
    const reasons = CHORD_ERROR_REASONS[code];
    if (reason === undefined ? code === "invalid" : !reasons.includes(reason)) {
        throw envelopeError(`reason not allowed for ${code}`);
    }
    if (typeof message !== "string")
        throw envelopeError("message is not a string");
    // The checks above establish the pairing.
    return new ChordError(json);
}
const ENVELOPE_KEYS = new Set(["code", "reason", "message", "details"]);
function envelopeError(problem) {
    return new Error(`Invalid ChordError JSON: ${problem}`);
}
//# sourceMappingURL=errors.js.map