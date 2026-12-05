// Bodies on the remote, encoded and decoded as streams, so neither side holds a whole batch or snapshot in memory:
// gzip-compressed JSON lines, one outbox commit (a batch) or one archive part (a snapshot) per line. gzip, because
// `CompressionStream` offers it in Node, Workers, and browsers alike, and a browser viewer reads batches too.
import { decodeJsonl, encodeJsonl } from "../store/jsonl.js";
import { decodeLogLine, encodeLogLine, LogFormatError } from "./lines.js";
/** The bytes a chunk of encoded lines collects before it is compressed. */
const CHUNK = 64 * 1024;
/** A batch body: `commits` as gzip-compressed JSON lines, read from `commits` only as the body is read. */
export function encodeBatch(commits) {
    return encodeLogLines((async function* () {
        for await (const commit of commits)
            yield encodeLogLine(commit);
    })());
}
/** The commits of a batch body, in order, as they arrive. */
export async function* decodeBatch(body) {
    for await (const { commit } of decodeBatchLines(body))
        yield commit;
}
/** The commits of a batch body with the size of each line, for callers that bound what they hold. */
export async function* decodeBatchLines(body) {
    let previous = 0;
    for await (const { text, number } of lines(gunzip(body))) {
        const commit = decodeLogLine(text, number);
        if (commit.seq <= previous)
            throw new LogFormatError(`Log line ${number} does not increase the sequence`);
        previous = commit.seq;
        yield { commit, bytes: text.length + 1 };
    }
}
/** A snapshot body: a store archive (`store.export()`), one part per JSON line, gzip-compressed. */
export function encodeSnapshot(parts) {
    return gzip(encodeJsonl(parts));
}
/** The parts of a snapshot body as they arrive, unchecked: `importStore()` checks them (a trust boundary). */
export function decodeSnapshot(body) {
    return decodeJsonl(gunzip(body));
}
/** A batch body of log lines already encoded (`encodeLogLine`), gzip-compressed in chunks of whole lines. */
export function encodeLogLines(lines) {
    return gzip((async function* () {
        const encoder = new TextEncoder();
        let pending = "";
        for await (const line of lines) {
            pending += line;
            if (pending.length >= CHUNK) {
                yield encoder.encode(pending);
                pending = "";
            }
        }
        if (pending.length > 0)
            yield encoder.encode(pending);
    })());
}
/** The lines of decompressed `chunks` without their newlines; a body that ends inside a line is an error. */
async function* lines(chunks) {
    const decoder = new TextDecoder("utf-8", { fatal: true });
    let rest = "";
    let number = 0;
    const decode = (chunk) => {
        try {
            return chunk === undefined ? decoder.decode() : decoder.decode(chunk, { stream: true });
        }
        catch (error) {
            throw new LogFormatError(`Log line ${number + 1} is not UTF-8`, { cause: error });
        }
    };
    for await (const chunk of chunks) {
        // Only the new text is scanned, so a long line arriving in many chunks is not rescanned per chunk.
        const text = decode(chunk);
        let start = 0;
        for (let end = text.indexOf("\n"); end >= 0; end = text.indexOf("\n", start)) {
            const line = rest + text.slice(start, end);
            rest = "";
            start = end + 1;
            yield { text: line, number: ++number };
        }
        rest += text.slice(start);
    }
    rest += decode();
    if (rest.length > 0)
        throw new LogFormatError(`The body ends inside log line ${number + 1}`);
}
function gzip(chunks) {
    return pipe(chunks, new CompressionStream("gzip"));
}
function gunzip(chunks) {
    return pipe(chunks, new DecompressionStream("gzip"));
}
/**
 * `chunks` through `transform`, as they come: the source is written while the output is read, so each holds no more
 * than the stream's buffers. Stopping early, or a failure on either side, ends the source too (its `return()`, which
 * for an export gives the store's commit queue back).
 */
async function* pipe(chunks, transform) {
    const writer = transform.writable.getWriter();
    const reader = transform.readable.getReader();
    const writing = (async () => {
        try {
            for await (const chunk of chunks)
                await writer.write(chunk);
            await writer.close();
        }
        catch (error) {
            await writer.abort(error).catch(() => { });
            throw error;
        }
    })();
    // Its failure reaches the reader too (the abort errors the readable side); this only keeps it from going unhandled.
    writing.catch(() => { });
    let done = false;
    try {
        while (true) {
            const result = await reader.read();
            if (result.done)
                break;
            yield result.value;
        }
        done = true;
        await writing;
    }
    finally {
        if (!done)
            await reader.cancel().catch(() => { });
        reader.releaseLock();
    }
}
//# sourceMappingURL=batch.js.map