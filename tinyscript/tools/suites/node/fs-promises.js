// node:fs/promises for the suites harness: each call is the host's `node` request for Node.js's own
// function (tools/suites/host.mjs), awaited. The request is synchronous: transcript programs reach
// tinyscript:host through tests/lib/host.js, which offers request alone.
import {request} from "tinyscript:host";
import {contents, data, entries, path, stats} from "./fs-common.js";

function call(name, args) {
    return Promise.resolve().then(() => request("node", ["fs", `${name}Sync`, ...args]));
}

export async function readFile(file, options) { return contents(await call("readFile", [path(file), options])); }
export async function writeFile(file, value, options) { await call("writeFile", [path(file), data(value), options]); }
export async function appendFile(file, value, options) { await call("appendFile", [path(file), data(value), options]); }
export function mkdir(file, options) { return call("mkdir", [path(file), options]); }
export async function rm(file, options) { await call("rm", [path(file), options]); }
export async function rmdir(file, options) { await call("rmdir", [path(file), options]); }
export async function unlink(file) { await call("unlink", [path(file)]); }
export function mkdtemp(prefix) { return call("mkdtemp", [String(prefix)]); }
export async function rename(from, to) { await call("rename", [path(from), path(to)]); }
export async function copyFile(from, to) { await call("copyFile", [path(from), path(to)]); }
export function realpath(file) { return call("realpath", [path(file)]); }
export function readlink(file) { return call("readlink", [path(file)]); }
export async function symlink(target, file) { await call("symlink", [path(target), path(file)]); }
export async function chmod(file, mode) { await call("chmod", [path(file), mode]); }
export async function access(file, mode) { await call("access", [path(file), mode]); }
export async function truncate(file, length) { await call("truncate", [path(file), length]); }
export async function stat(file, options) { return stats(await call("stat", [path(file), options])); }
export async function lstat(file, options) { return stats(await call("lstat", [path(file), options])); }
export async function readdir(file, options) { return entries(await call("readdir", [path(file), options])); }

export default {readFile, writeFile, appendFile, mkdir, rm, rmdir, unlink, mkdtemp, rename, copyFile, realpath,
    readlink, symlink, chmod, access, truncate, stat, lstat, readdir};
