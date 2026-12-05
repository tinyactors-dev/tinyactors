// Log lines: one outbox commit as one JSON line of a sync body, in an envelope with its version, encoded and decoded.
/**
 * Version of the line envelope. It changes when the envelope changes; the writes inside carry the store outbox's own
 * `format`, which `applyBatch()` checks.
 */
export const LOG_VERSION = 2;
/**
 * A body that is no valid log: a line that does not parse, a sequence that does not rise, a body that does not match
 * its slot.
 */
export class LogFormatError extends Error {
    constructor(message, options) {
        super(message, options);
        this.name = "LogFormatError";
    }
}
/** One outbox commit as a JSON line, terminated by a newline. */
export function encodeLogLine(commit) {
    const line = { v: LOG_VERSION, seq: commit.seq, nextId: commit.nextId, writes: commit.writes };
    return `${JSON.stringify(line)}\n`;
}
/**
 * One line (without its newline) as an outbox commit; `number` names the line in errors. A line of an unknown version
 * is an error: an older pi must not apply writes it does not understand. The writes themselves are checked by
 * `applyBatch()`, a trust boundary.
 */
export function decodeLogLine(text, number) {
    let value;
    try {
        value = JSON.parse(text);
    }
    catch (error) {
        throw new LogFormatError(`Log line ${number} is not JSON`, { cause: error });
    }
    if (typeof value !== "object" || value === null || Array.isArray(value)) {
        throw new LogFormatError(`Log line ${number} is not an object`);
    }
    const line = value;
    if (line.v !== LOG_VERSION)
        throw new LogFormatError(`Log line ${number} has unknown version ${String(line.v)}`);
    if (typeof line.seq !== "number" || !Number.isSafeInteger(line.seq) || line.seq < 1) {
        throw new LogFormatError(`Log line ${number} has no valid sequence`);
    }
    if (typeof line.nextId !== "number" || !Number.isSafeInteger(line.nextId)) {
        throw new LogFormatError(`Log line ${number} has no valid next id`);
    }
    if (!Array.isArray(line.writes))
        throw new LogFormatError(`Log line ${number} has no writes`);
    return { seq: line.seq, nextId: line.nextId, writes: line.writes };
}
//# sourceMappingURL=lines.js.map