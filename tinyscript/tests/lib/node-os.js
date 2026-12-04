// node:os for transcript programs: each call is a tinyscript:host request
// the transcript answers (decision d-node-shims; never shipped). EOL is the
// POSIX one; constants hold nothing a transcript would answer.
import {request} from "tinyscript:host";

export const EOL = "\n";

export function homedir() {
    return request("os.homedir", []);
}

export function tmpdir() {
    return request("os.tmpdir", []);
}

export function hostname() {
    return request("os.hostname", []);
}

export function platform() {
    return request("os.platform", []);
}

export function type() {
    return request("os.type", []);
}

export function arch() {
    return request("os.arch", []);
}

export function release() {
    return request("os.release", []);
}

export function cpus() {
    return request("os.cpus", []);
}

export function totalmem() {
    return request("os.totalmem", []);
}

export function freemem() {
    return request("os.freemem", []);
}

export function userInfo() {
    return request("os.userInfo", []);
}


// The module whole, for programs that import it as a default.
export default {EOL, homedir, tmpdir, hostname, platform, type, arch, release, cpus, totalmem,
    freemem, userInfo};
