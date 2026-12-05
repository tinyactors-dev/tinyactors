// Errors on the wire: a ChordError's JSON or a plugin's code, message and details; never a stack or a cause.
import { isChordError, PluginError } from "../data/index.js";
import { chordErrorFromJson } from "../data/internal.js";
/** What crosses for a thrown value: a ChordError, a PluginError, or anything else as the plugin code `internal`. */
export function wireError(error) {
    if (isChordError(error))
        return { kind: "chord", error: error.toJSON() };
    if (error instanceof PluginError) {
        const { code, message, details } = error;
        return { kind: "plugin", code, message, ...(details === undefined ? {} : { details }) };
    }
    return { kind: "plugin", code: "internal", message: error instanceof Error ? error.message : String(error) };
}
/** The error a consumer rethrows. A malformed ChordError envelope throws (a protocol error). */
export function errorFromWire(error) {
    if (error.kind === "chord")
        return chordErrorFromJson(error.error);
    // Fresh JSON from the link: details are JSON.
    return new PluginError(error.code, error.message, error.details);
}
//# sourceMappingURL=errors.js.map