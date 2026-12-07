// node:os for the suites harness: each call is the host's `node` request for Node.js's own
// function (tools/suites/host.mjs).
import {request} from "tinyscript:host";

function call(name) {
    return request("node", ["os", name]);
}

export const EOL = call("EOL");
export function tmpdir() { return call("tmpdir"); }
export function homedir() { return call("homedir"); }
export function hostname() { return call("hostname"); }
export function platform() { return call("platform"); }
export function arch() { return call("arch"); }
export function type() { return call("type"); }
export function release() { return call("release"); }
export function uptime() { return call("uptime"); }
export function totalmem() { return call("totalmem"); }
export function freemem() { return call("freemem"); }
export function endianness() { return call("endianness"); }
export function cpus() { return call("cpus"); }
export function userInfo() { return call("userInfo"); }

export default {EOL, tmpdir, homedir, hostname, platform, arch, type, release, uptime, totalmem, freemem, endianness,
    cpus, userInfo};
