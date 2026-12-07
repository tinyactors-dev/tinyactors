// The Node.js host every engine of the suites harness talks to: host protocol version 2's requests,
// async requests and notifications (spec/host-protocol-v2.xml), answered from Node.js's real
// standard library. Tinyscript reaches it with frames (Backend A through tinyscript-runtime.wasm's
// interpreter, Backend B through its intrinsics); quickjs-wasi with the same method names and
// arguments through host functions (engines.mjs). One NodeHost serves one program run.
//
// Methods:
//   console.write [text]                 the program's output, one line per call
//   clock.now [], random.next []         Date.now() and Math.random()
//   timer.set [delay] (async)            answered undefined once delay milliseconds passed
//   timer.cancel [id] (notification)     the timer's reply is never sent
//   node [module, name, ...args]         a call of Node.js's module export (nodeCall below), as a
//                                        request (sync) or an async request (a promise's value)

import * as fs from 'node:fs';
import * as fsPromises from 'node:fs/promises';
import * as os from 'node:os';
import * as path from 'node:path';
import * as crypto from 'node:crypto';
import * as url from 'node:url';
import * as util from 'node:util';

export const REQUEST = 0, ASYNC_REQUEST = 1, REPLY = 2, THROWN_REPLY = 3, NOTIFICATION = 4;

// A value as the value table carries it: plain data, bytes for a Buffer, a Stats as a record.
function plain(value, depth = 0) {
    if (value === undefined || value === null || typeof value !== 'object') return typeof value === 'function' ? undefined : value;
    if (depth > 32) return null;
    if (value instanceof Uint8Array) return new Uint8Array(value.buffer, value.byteOffset, value.byteLength).slice();
    if (value instanceof fs.Stats || value instanceof fs.Dirent) {
        const kind = value.isFile() ? 'file' : value.isDirectory() ? 'directory' : value.isSymbolicLink() ? 'symlink' : 'other';
        const record = { kind, name: value.name };
        for (const key of ['size', 'mode', 'mtimeMs', 'atimeMs', 'ctimeMs', 'birthtimeMs', 'ino', 'dev', 'nlink', 'uid', 'gid'])
            if (typeof value[key] === 'number') record[key] = value[key];
        return record;
    }
    if (value instanceof Error) return { name: value.name, message: value.message, code: value.code };
    if (value instanceof Date) return value.getTime();
    if (Array.isArray(value)) return value.map((item) => plain(item, depth + 1));
    const record = {};
    for (const [key, item] of Object.entries(value)) if (typeof item !== 'function') record[key] = plain(item, depth + 1);
    return record;
}

// The calls a node:* shim makes, by module: Node.js's own functions, with arguments and results
// in the value table's form.
const modules = {
    fs: {
        ...Object.fromEntries(['readFileSync', 'writeFileSync', 'appendFileSync', 'existsSync', 'mkdirSync', 'rmSync', 'unlinkSync',
            'mkdtempSync', 'renameSync', 'copyFileSync', 'rmdirSync', 'realpathSync', 'readlinkSync', 'symlinkSync', 'chmodSync',
            'accessSync', 'truncateSync', 'utimesSync'].map((name) => [name, fs[name]])),
        statSync: (p, o) => fs.statSync(p, { ...o, throwIfNoEntry: o?.throwIfNoEntry ?? true }),
        lstatSync: (p, o) => fs.lstatSync(p, { ...o, throwIfNoEntry: o?.throwIfNoEntry ?? true }),
        readdirSync: (p, o) => fs.readdirSync(p, o),
    },
    'fs/promises': Object.fromEntries(['readFile', 'writeFile', 'appendFile', 'mkdir', 'rm', 'unlink', 'mkdtemp', 'rename',
        'copyFile', 'rmdir', 'realpath', 'readlink', 'symlink', 'chmod', 'access', 'truncate', 'utimes', 'stat', 'lstat',
        'readdir'].map((name) => [name, fsPromises[name]])),
    os: {
        tmpdir: os.tmpdir, homedir: os.homedir, hostname: os.hostname, platform: os.platform, arch: os.arch, type: os.type,
        release: os.release, uptime: os.uptime, totalmem: os.totalmem, freemem: os.freemem, endianness: os.endianness,
        cpus: () => os.cpus().map(({ model, speed }) => ({ model, speed })), userInfo: () => plain(os.userInfo()),
        EOL: () => os.EOL,
    },
    path: { resolve: path.resolve, relative: path.relative, normalize: path.normalize, join: path.join },
    crypto: {
        randomBytes: (n) => crypto.randomBytes(n),
        randomUUID: () => crypto.randomUUID(),
        hash: (algorithm, data, encoding) => {
            const digest = crypto.createHash(algorithm).update(typeof data === 'string' ? data : Buffer.from(data)).digest();
            return encoding ? digest.toString(encoding) : digest;
        },
        hmac: (algorithm, key, data, encoding) => {
            const digest = crypto.createHmac(algorithm, typeof key === 'string' ? key : Buffer.from(key))
                .update(typeof data === 'string' ? data : Buffer.from(data)).digest();
            return encoding ? digest.toString(encoding) : digest;
        },
        timingSafeEqual: (a, b) => crypto.timingSafeEqual(Buffer.from(a), Buffer.from(b)),
    },
    url: { fileURLToPath: url.fileURLToPath, pathToFileURL: (p) => url.pathToFileURL(p).href },
    util: { format: util.format, inspect: (value, options) => util.inspect(value, options) },
    process: {
        cwd: () => process.cwd(), env: () => ({ ...process.env }), argv: () => process.argv.slice(0, 2),
        platform: () => process.platform, arch: () => process.arch, version: () => process.version,
        versions: () => ({ ...process.versions }), pid: () => process.pid, hrtime: () => process.hrtime(),
        memoryUsage: () => ({ ...process.memoryUsage() }), uptime: () => process.uptime(),
        stdout: (text) => { process.stdout.write(typeof text === 'string' ? text : Buffer.from(text)); },
        stderr: (text) => { process.stderr.write(typeof text === 'string' ? text : Buffer.from(text)); },
    },
};

export class HostError extends Error {}

export class NodeHost {
    constructor({ cwd = process.cwd(), echo = false } = {}) {
        this.cwd = cwd;
        this.echo = echo;
        this.lines = [];
        this.timers = new Map(); // id -> Node.js timeout
        this.inFlight = new Set(); // async request ids not yet answered
        this.done = []; // reply frames, in the order their work finished: [kind, id, value]
        this.wake = null;
        this.calls = 0;
    }

    write(value) {
        const text = typeof value === 'string' ? value : value instanceof Uint8Array ? new TextDecoder().decode(value) : String(value);
        this.lines.push(text);
        if (this.echo) process.stdout.write(`${text}\n`);
    }

    get output() {
        return this.lines.length ? `${this.lines.join('\n')}\n` : '';
    }

    // Whether an async request still waits for its reply.
    get pending() {
        return this.inFlight.size !== 0;
    }

    finish(frame) {
        if (!this.inFlight.delete(frame[1])) return;
        this.done.push(frame);
        if (this.wake) { const wake = this.wake; this.wake = null; wake(); }
    }

    // The next reply frame whose work finished, once one has.
    async next() {
        while (this.done.length === 0) {
            if (!this.pending) return null;
            await new Promise((resolve) => { this.wake = resolve; });
        }
        return this.done.shift();
    }

    // A request: its value, or a HostError the engine throws as a thrown reply.
    request(method, args) {
        this.calls++;
        switch (method) {
        case 'console.write': this.write(args[0]); return null;
        case 'clock.now': return Date.now();
        case 'random.next': return Math.random();
        case 'node': return this.nodeCall(args);
        default: throw Object.assign(new HostError(`the suites host has no method ${method}`), { name: 'Error' });
        }
    }

    // An async request: its reply frame comes later, through next().
    requestAsync(id, method, args) {
        this.calls++;
        this.inFlight.add(id);
        if (method === 'timer.set') {
            this.timers.set(id, setTimeout(() => { this.timers.delete(id); this.finish([REPLY, id, undefined]); }, Math.max(0, args[0] ?? 0)));
            return;
        }
        const work = method === 'node' ? Promise.resolve().then(() => this.nodeCall(args, true)) : Promise.reject(
            Object.assign(new HostError(`the suites host has no method ${method}`), { name: 'Error' }));
        work.then((value) => this.finish([REPLY, id, value]), (error) => this.finish([THROWN_REPLY, id, this.error(error)]));
    }

    notify(method, args) {
        this.calls++;
        if (method === 'console.write') this.write(args[0]);
        else if (method === 'timer.cancel') {
            const id = args[0];
            clearTimeout(this.timers.get(id));
            this.timers.delete(id);
            this.inFlight.delete(id);
        }
    }

    // [module, name, ...args]: Node.js's function called; an async request awaits what it returns.
    nodeCall([module, name, ...args], awaited = false) {
        const functions = modules[module];
        if (!functions || !Object.hasOwn(functions, name)) throw Object.assign(new HostError(`node:${module} ${name} is not bridged`), { name: 'Error' });
        const result = functions[name](...args);
        return awaited && result instanceof Promise ? result.then((value) => plain(value)) : plain(result);
    }

    error(error) {
        return { name: error?.name ?? 'Error', message: error?.message ?? String(error), code: error?.code };
    }

    // A frame from Tinyscript: the reply frame for a request, null for anything else.
    serviceFrame(frame) {
        const [kind, ...rest] = frame;
        if (kind === NOTIFICATION) { this.notify(rest[0], rest[1]); return null; }
        const [id, method, args] = rest;
        if (kind === ASYNC_REQUEST) { this.requestAsync(id, method, args); return null; }
        try {
            return [REPLY, id, this.request(method, args)];
        } catch (error) {
            return [THROWN_REPLY, id, this.error(error)];
        }
    }

    dispose() {
        for (const timer of this.timers.values()) clearTimeout(timer);
        this.timers.clear();
        this.inFlight.clear();
    }
}
