// node:process for the suites harness: the host's Node.js process facts, read once when the module
// loads (tools/suites/host.mjs). stdout and stderr write to the program's output; exit throws.
import {request} from "tinyscript:host";
import {EventEmitter} from "node:events";

function call(name, args) {
    return request("node", ["process", name, ...(args ?? [])]);
}

// Output without a line break waits for the rest of its line.
let line = "";
function write(text) {
    line += String(text);
    let at = line.indexOf("\n");
    while (at >= 0) {
        request("console.write", [line.slice(0, at)]);
        line = line.slice(at + 1);
        at = line.indexOf("\n");
    }
    return true;
}

class Process extends EventEmitter {
    constructor() {
        super();
        this.env = call("env");
        this.argv = call("argv");
        this.platform = call("platform");
        this.arch = call("arch");
        this.version = call("version");
        this.versions = call("versions");
        this.pid = call("pid");
        this.exitCode = undefined;
        this.stdout = {write, isTTY: false, columns: 80};
        this.stderr = {write, isTTY: false, columns: 80};
        const hrtime = (previous) => {
            const [seconds, nanoseconds] = call("hrtime");
            if (previous === undefined) return [seconds, nanoseconds];
            const total = (seconds - previous[0]) * 1e9 + nanoseconds - previous[1];
            return [Math.floor(total / 1e9), total % 1e9];
        };
        hrtime.bigint = () => {
            const [seconds, nanoseconds] = call("hrtime");
            return BigInt(seconds) * 1000000000n + BigInt(nanoseconds);
        };
        this.hrtime = hrtime;
    }

    cwd() { return call("cwd"); }
    uptime() { return call("uptime"); }
    memoryUsage() { return call("memoryUsage"); }
    nextTick(callback, ...args) { queueMicrotask(() => callback(...args)); }
    emitWarning() {}
    exit(code) {
        throw new Error(`process.exit(${code ?? this.exitCode ?? 0})`);
    }
}

const process = new Process();
export const env = process.env;
export const argv = process.argv;
export const platform = process.platform;
export const version = process.version;
export const versions = process.versions;
export const stdout = process.stdout;
export const stderr = process.stderr;
export const nextTick = process.nextTick;
export function cwd() { return process.cwd(); }
export default process;
