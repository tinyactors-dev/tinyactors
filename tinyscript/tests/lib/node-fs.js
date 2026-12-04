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
