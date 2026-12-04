// node:fs for transcript programs: each call is a tinyscript:host request
// the transcript answers (decision d-node-shims; never shipped). A missing
// file is a reply that throws {name: "Error", code: "ENOENT", message}.
import {request} from "tinyscript:host";

function encodingOf(options) {
    if (typeof options === "string") return options;
    if (options !== null && typeof options === "object" && typeof options.encoding === "string")
        return options.encoding;
    return null;
}

export function readFileSync(path, options) {
    return request("fs.readFile", [String(path), encodingOf(options)]);
}

export function writeFileSync(path, data, options) {
    request("fs.writeFile", [String(path), data, encodingOf(options)]);
}

export function existsSync(path) {
    return request("fs.exists", [String(path)]) === true;
}

export function readdirSync(path) {
    return request("fs.readdir", [String(path)]);
}

export function mkdirSync(path, options) {
    const recursive = options !== null && typeof options === "object" && options.recursive === true;
    return request("fs.mkdir", [String(path), recursive]);
}

// fs.stat answers {kind: "file" | "directory" | "other", size, mtimeMs}.
function stats(answer) {
    return {
        size: answer.size,
        mtimeMs: answer.mtimeMs,
        isFile() { return answer.kind === "file"; },
        isDirectory() { return answer.kind === "directory"; },
        isSymbolicLink() { return false; },
    };
}

export function statSync(path) {
    return stats(request("fs.stat", [String(path)]));
}

export function appendFileSync(path, data, options) {
    request("fs.appendFile", [String(path), data, encodingOf(options)]);
}

export function rmSync(path, options) {
    const recursive = options !== null && typeof options === "object" && options.recursive === true;
    request("fs.rm", [String(path), recursive]);
}

export function unlinkSync(path) {
    request("fs.rm", [String(path), false]);
}

export function mkdtempSync(prefix) {
    return request("fs.mkdtemp", [String(prefix)]);
}

// The module whole, for programs that import it as a default.
export default {readFileSync, writeFileSync, existsSync, readdirSync, mkdirSync, statSync,
    appendFileSync, rmSync, unlinkSync, mkdtempSync};
