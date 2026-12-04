// node:child_process for transcript programs: each call is a tinyscript:host
// request the transcript answers (decision d-node-shims; never shipped).
// Only the synchronous calls: a command that fails is a reply that throws
// {name: "Error", status, stdout, stderr, message}, as execSync's error is.

import {request} from "tinyscript:host";

// The options a transcript can see: where the command runs and how its
// output is decoded. Environment, timeouts and stdio are the host's.
function optionsOf(options) {
    const seen = {cwd: null, encoding: null, input: null};
    if (options === null || typeof options !== "object") return seen;
    if (typeof options.cwd === "string") seen.cwd = options.cwd;
    if (typeof options.encoding === "string") seen.encoding = options.encoding;
    if (typeof options.input === "string") seen.input = options.input;
    return seen;
}

function argumentsOf(args) {
    const list = [];
    if (args === undefined || args === null) return list;
    for (const argument of args) list.push(String(argument));
    return list;
}

export function execSync(command, options) {
    return request("child_process.execSync", [String(command), optionsOf(options)]);
}

export function execFileSync(file, args, options) {
    return request("child_process.execFileSync", [String(file), argumentsOf(args), optionsOf(options)]);
}

// spawnSync never throws for a failing command: the reply is its result,
// {status, stdout, stderr}, and the error, when the command did not start.
export function spawnSync(command, args, options) {
    return request("child_process.spawnSync", [String(command), argumentsOf(args), optionsOf(options)]);
}


// The module whole, for programs that import it as a default.
export default {execSync, execFileSync, spawnSync};
