// Parts on links (R1, R2, Q2, §22): a value as it crosses a link (JSON text at its origin, its bytes once received, or
// deflated by its origin), the size limits per part, compression at the origin, and opening a part where it is owned:
// its size checked before anything is parsed or inflated, a deflated part inflated within the decoded limit.
import { ChordError } from "../data/index.js";
import { chordMetrics } from "../telemetry.js";
/**
 * A JSON part deflated (raw deflate) by its origin. A host without a synchronous compressor inflates it before its
 * owner handles the message (`inflateAsync`) and keeps the outcome here for the owner to open.
 */
export class DeflatedPart {
    bytes;
    /** The asynchronous inflate's outcome; `undefined` until one ran. */
    inflated;
    constructor(bytes) {
        this.bytes = bytes;
    }
}
const MiB = 1024 * 1024;
/** The limits of untrusted links unless set (Q2); trusted links (IPC) have none. */
const UNTRUSTED = { part: 16 * MiB, decoded: 64 * MiB };
const NONE = { part: Number.POSITIVE_INFINITY, decoded: Number.POSITIVE_INFINITY };
/** The limits of a link: the ones set, the defaults of its trust for the others. */
export function linkLimits(trusted, limits = {}) {
    const defaults = trusted ? NONE : UNTRUSTED;
    return { part: limits.part ?? defaults.part, decoded: limits.decoded ?? defaults.decoded };
}
/** JSON parts above this many UTF-8 bytes are compressed at their origin (a protocol constant). */
export const COMPRESS_ABOVE = 16 * 1024;
const UTF8 = new TextEncoder();
/**
 * A JSON part at its origin: deflated when the host compresses, its UTF-8 bytes are above `COMPRESS_ABOVE` and
 * deflating made it smaller; otherwise the text, or its bytes once they were encoded (never encoded twice). Counts one
 * deflate (`chord.link.deflates`).
 */
export function originPart(json, compression, context) {
    // A UTF-16 unit is at most three UTF-8 bytes: a text this short is within the threshold without encoding it.
    if (compression === undefined || json.length * 3 <= COMPRESS_ABOVE)
        return json;
    const bytes = UTF8.encode(json);
    if (bytes.byteLength <= COMPRESS_ABOVE)
        return bytes;
    chordMetrics(context.telemetry.metrics).counter("chord.link.deflates").add(1);
    const deflated = compression.deflate(bytes);
    return deflated.byteLength < bytes.byteLength ? new DeflatedPart(deflated) : bytes;
}
/**
 * The `too_large/part` error of a part whose size on the wire (its UTF-8 bytes; a deflated part's deflated bytes) is
 * above `limit`; `undefined` within it. Nothing is parsed or inflated.
 */
export function oversized(part, limit) {
    if (limit === Number.POSITIVE_INFINITY || within(part, limit))
        return undefined;
    const size = sizeOf(part);
    return size > limit ? tooLarge(size, limit, "wire") : undefined;
}
/**
 * The JSON of a part its owner is about to parse: its size checked against `limits.part` first, then its decoded size
 * against `limits.decoded`, a deflated part inflated within it (synchronously with `compression`, or by the
 * asynchronous inflate that ran ahead of its owner). Throws `too_large/part` past a limit; throws a plain error for a
 * deflated part nothing inflated or that is no raw deflate stream (a protocol error). Counts one synchronous inflate
 * (`chord.link.inflates`).
 */
export function openPart(part, limits, compression, context) {
    const wire = oversized(part, limits.part);
    if (wire !== undefined)
        throw wire;
    if (!(part instanceof DeflatedPart)) {
        // Not deflated: its decoded size is its size.
        const size = limits.decoded === Number.POSITIVE_INFINITY || within(part, limits.decoded) ? 0 : sizeOf(part);
        if (size > limits.decoded)
            throw tooLarge(size, limits.decoded, "decoded");
        return part;
    }
    let inflated = part.inflated;
    if (inflated === undefined) {
        if (compression === undefined)
            throw new Error("part: a deflated part this host did not inflate");
        chordMetrics(context.telemetry.metrics).counter("chord.link.inflates").add(1);
        inflated = compression.inflate(part.bytes, limits.decoded);
    }
    switch (inflated.kind) {
        case "bytes":
            return inflated.bytes;
        case "too_large":
            throw tooLarge(undefined, limits.decoded, "decoded");
        case "corrupt":
            throw new Error("part: no raw deflate stream", { cause: inflated.error });
    }
}
/**
 * Inflates `part` with the web `DecompressionStream` (a host without a synchronous compressor), counting output bytes
 * and stopping past `limit`; the outcome is kept on the part. `signal` (the link's close) cancels the stream at once,
 * leaving no outcome. Counts one inflate (`chord.link.inflates`).
 */
export async function inflateAsync(part, limit, signal, context) {
    chordMetrics(context.telemetry.metrics).counter("chord.link.inflates").add(1);
    const reader = new Blob([part.bytes])
        .stream()
        .pipeThrough(new DecompressionStream("deflate-raw"))
        .getReader();
    // A pending read settles once cancelled: nothing of the stream outlives the link.
    const cancel = () => void reader.cancel().catch(() => { });
    signal.addEventListener("abort", cancel, { once: true });
    const chunks = [];
    let length = 0;
    try {
        for (;;) {
            const { done, value } = await reader.read();
            if (done || signal.aborted)
                break;
            length += value.byteLength;
            if (length > limit) {
                cancel();
                part.inflated = { kind: "too_large" };
                return;
            }
            chunks.push(value);
        }
    }
    catch (error) {
        if (!signal.aborted)
            part.inflated = { kind: "corrupt", error };
        return;
    }
    finally {
        signal.removeEventListener("abort", cancel);
    }
    if (signal.aborted)
        return;
    const bytes = new Uint8Array(length);
    let offset = 0;
    for (const chunk of chunks) {
        bytes.set(chunk, offset);
        offset += chunk.byteLength;
    }
    part.inflated = { kind: "bytes", bytes };
}
/**
 * Whether text is within `limit` by its length alone: a UTF-16 unit is at most three UTF-8 bytes, so a text up to a
 * third of the limit is not walked (a served hold's params text is checked again at each placement).
 */
function within(part, limit) {
    return typeof part === "string" && part.length * 3 <= limit;
}
/** A part's size on the wire: its UTF-8 bytes (counted for text, without encoding it). */
function sizeOf(part) {
    if (typeof part !== "string")
        return part instanceof DeflatedPart ? part.bytes.byteLength : part.byteLength;
    let size = part.length;
    for (let index = 0; index < part.length; index++) {
        const unit = part.charCodeAt(index);
        if (unit < 0x80)
            continue;
        if (unit < 0x800)
            size += 1;
        else if (unit >= 0xd800 && unit < 0xdc00 && (part.charCodeAt(index + 1) & 0xfc00) === 0xdc00) {
            // A surrogate pair: four bytes for two units.
            size += 2;
            index++;
        }
        else
            size += 2;
    }
    return size;
}
/** The error of a part past a limit (`size` unknown while inflating). */
function tooLarge(size, limit, measure) {
    const what = size === undefined ? "a part" : `a part of ${size} bytes`;
    const message = `${what} is over the ${measure} limit of ${limit} bytes`;
    return new ChordError({ code: "too_large", reason: "part", message });
}
//# sourceMappingURL=part.js.map