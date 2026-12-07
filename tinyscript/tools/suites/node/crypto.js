// node:crypto for the suites harness: random values, hashes and HMACs computed by the host's
// Node.js (tools/suites/host.mjs). A hash collects its input and digests it in one request.
import {request} from "tinyscript:host";
import {Buffer} from "node:buffer";

function call(name, args) {
    return request("node", ["crypto", name, ...args]);
}

function digested(value) {
    return typeof value === "string" ? value : Buffer.wrap(value);
}

// Chunks as the host takes them: one string when every chunk is text, else bytes.
function joined(chunks) {
    if (chunks.every((chunk) => typeof chunk === "string")) return chunks.join("");
    return Buffer.concat(chunks.map((chunk) => typeof chunk === "string" ? Buffer.from(chunk) : chunk));
}

class Hash {
    constructor(algorithm, key) {
        this.algorithm = algorithm;
        this.key = key;
        this.chunks = [];
    }

    update(chunk, encoding) {
        this.chunks.push(typeof chunk === "string" && encoding !== undefined ? Buffer.from(chunk, encoding) : chunk);
        return this;
    }

    digest(encoding) {
        const input = joined(this.chunks);
        return digested(this.key === undefined ? call("hash", [this.algorithm, input, encoding])
            : call("hmac", [this.algorithm, this.key, input, encoding]));
    }
}

export function createHash(algorithm) { return new Hash(algorithm); }
export function createHmac(algorithm, key) { return new Hash(algorithm, key); }
export function hash(algorithm, data, encoding) { return digested(call("hash", [algorithm, data, encoding ?? "hex"])); }
export function randomBytes(size) { return Buffer.wrap(call("randomBytes", [size])); }
export function randomUUID() { return call("randomUUID", []); }
export function timingSafeEqual(a, b) { return call("timingSafeEqual", [a, b]); }

export function randomInt(min, max) {
    if (max === undefined) { max = min; min = 0; }
    return min + Math.floor(Math.random() * (max - min));
}

export function getRandomValues(array) {
    const bytes = call("randomBytes", [array.byteLength]);
    new Uint8Array(array.buffer, array.byteOffset, array.byteLength).set(bytes);
    return array;
}

export const webcrypto = {getRandomValues, randomUUID};

export default {createHash, createHmac, hash, randomBytes, randomUUID, timingSafeEqual, randomInt, getRandomValues,
    webcrypto};
