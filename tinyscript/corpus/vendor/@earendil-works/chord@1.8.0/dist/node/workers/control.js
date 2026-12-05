// The control channel between the server and a worker (slice 10 §3): JSON messages beside the link's `Uint8Array`
// frames on one IPC channel (the IPC link skips them), and errors as they cross it (`{ message, code?, reason? }`,
// never a stack or a cause).
import { ChordError, isChordError } from "../../data/index.js";
import { chordErrorFromJson } from "../../data/internal.js";
/** `message` in its envelope, as it goes over the IPC channel. */
export function envelope(message) {
    return { [ENVELOPE]: message };
}
/** The envelope's key: a control message is `{ "chord.workers": message }`. */
const ENVELOPE = "chord.workers";
/**
 * The control message in an IPC message, or `undefined` for anything else (a link frame, the app's own). A trust
 * boundary in name only: both ends are the app's processes, so only the envelope is checked.
 */
export function controlOf(message) {
    if (typeof message !== "object" || message === null || !(ENVELOPE in message))
        return undefined;
    // Sent by the other end of this channel through `envelope`.
    return message[ENVELOPE];
}
/** `error` as it crosses. */
export function crossed(error) {
    if (isChordError(error)) {
        return {
            message: error.message,
            code: error.code,
            ...(error.reason === undefined ? {} : { reason: error.reason }),
        };
    }
    return { message: error instanceof Error ? error.message : String(error) };
}
/** A crossed error as an error again: a ChordError when its code is one, an `Error` otherwise. */
export function uncrossed(error) {
    if (error.code === undefined)
        return new Error(error.message);
    try {
        return chordErrorFromJson({
            code: error.code,
            message: error.message,
            ...(error.reason === undefined ? {} : { reason: error.reason }),
        });
    }
    catch {
        return new Error(error.message);
    }
}
/** `report` as it crosses. */
export function crossedReport(report) {
    return {
        plugins: report.plugins,
        failed: report.failed.map(({ plugin, error }) => ({ plugin, error: crossed(error) })),
        objects: report.objects.map((each) => each.kind === "parked"
            ? {
                object: each.object,
                kind: each.kind,
                cause: { kind: each.cause.kind, error: crossed(each.cause.error) },
            }
            : each),
    };
}
/** A crossed report as a report again. */
export function uncrossedReport(report) {
    return {
        plugins: report.plugins,
        failed: report.failed.map(({ plugin, error }) => ({ plugin, error: uncrossed(error) })),
        objects: report.objects.map(({ object, kind, cause }) => {
            if (cause === undefined)
                return { object, kind: kind };
            const error = uncrossed(cause.error);
            // A parked object's cause is a ChordError on the worker; one that crossed without a code is wrapped as one.
            const chord = isChordError(error) ? error : new ChordError({ code: "unavailable", message: error.message });
            return { object, kind: "parked", cause: { kind: cause.kind, error: chord } };
        }),
    };
}
//# sourceMappingURL=control.js.map