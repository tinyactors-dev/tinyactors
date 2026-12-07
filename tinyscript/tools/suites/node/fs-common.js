// What node:fs and node:fs/promises share: how values cross to the host and back.
import {Buffer} from "node:buffer";

// What the host gets for a file's contents: text or bytes.
export function data(value) {
    return typeof value === "string" || value instanceof Uint8Array ? value : String(value);
}

export function path(value) {
    return value !== null && typeof value === "object" && value.protocol === "file:" ? value.pathname : String(value);
}

export function contents(value) {
    return typeof value === "string" ? value : Buffer.wrap(value);
}

// A stat or directory entry from the host: {kind, name, size, mtimeMs, ...}.
export function stats(answer) {
    if (answer === null || answer === undefined) return answer;
    const stats = {...answer};
    delete stats.kind;
    stats.isFile = () => answer.kind === "file";
    stats.isDirectory = () => answer.kind === "directory";
    stats.isSymbolicLink = () => answer.kind === "symlink";
    stats.isFIFO = () => false;
    stats.isSocket = () => false;
    stats.isBlockDevice = () => false;
    stats.isCharacterDevice = () => false;
    if (typeof answer.mtimeMs === "number") stats.mtime = new Date(answer.mtimeMs);
    return stats;
}

export function entries(answer) {
    return answer.map((entry) => typeof entry === "string" ? entry : stats(entry));
}
