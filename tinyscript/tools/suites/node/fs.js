// node:fs for the suites harness: each call is the host's `node` request for Node.js's own
// function (tools/suites/host.mjs); bytes come back as Buffers, stats as objects with Node.js's
// predicates. fs.promises is node:fs/promises.
import {request} from "tinyscript:host";
import {contents, data, entries, path, stats} from "./fs-common.js";
import * as promises from "node:fs/promises";

function call(name, args) {
    return request("node", ["fs", name, ...args]);
}

export function readFileSync(file, options) { return contents(call("readFileSync", [path(file), options])); }
export function writeFileSync(file, value, options) { call("writeFileSync", [path(file), data(value), options]); }
export function appendFileSync(file, value, options) { call("appendFileSync", [path(file), data(value), options]); }
export function existsSync(file) { return call("existsSync", [path(file)]); }
export function mkdirSync(file, options) { return call("mkdirSync", [path(file), options]); }
export function rmSync(file, options) { call("rmSync", [path(file), options]); }
export function rmdirSync(file, options) { call("rmdirSync", [path(file), options]); }
export function unlinkSync(file) { call("unlinkSync", [path(file)]); }
export function mkdtempSync(prefix) { return call("mkdtempSync", [String(prefix)]); }
export function renameSync(from, to) { call("renameSync", [path(from), path(to)]); }
export function copyFileSync(from, to) { call("copyFileSync", [path(from), path(to)]); }
export function realpathSync(file) { return call("realpathSync", [path(file)]); }
export function readlinkSync(file) { return call("readlinkSync", [path(file)]); }
export function symlinkSync(target, file) { call("symlinkSync", [path(target), path(file)]); }
export function chmodSync(file, mode) { call("chmodSync", [path(file), mode]); }
export function accessSync(file, mode) { call("accessSync", [path(file), mode]); }
export function truncateSync(file, length) { call("truncateSync", [path(file), length]); }
export function statSync(file, options) { return stats(call("statSync", [path(file), options])); }
export function lstatSync(file, options) { return stats(call("lstatSync", [path(file), options])); }
export function readdirSync(file, options) { return entries(call("readdirSync", [path(file), options])); }

export const constants = {F_OK: 0, R_OK: 4, W_OK: 2, X_OK: 1};
export {promises};

export default {readFileSync, writeFileSync, appendFileSync, existsSync, mkdirSync, rmSync, rmdirSync, unlinkSync,
    mkdtempSync, renameSync, copyFileSync, realpathSync, readlinkSync, symlinkSync, chmodSync, accessSync,
    truncateSync, statSync, lstatSync, readdirSync, constants, promises};
