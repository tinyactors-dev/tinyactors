// node:buffer for the suites harness: Buffer as a Uint8Array with Node.js's common statics and
// encodings (utf8, hex, base64, base64url, latin1), pure, without the host.

const HEX = "0123456789abcdef";
const BASE64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

function normalized(encoding) {
    const name = encoding === undefined || encoding === null ? "utf8" : String(encoding).toLowerCase();
    if (name === "utf-8") return "utf8";
    if (name === "binary") return "latin1";
    if (name === "ucs2" || name === "ucs-2" || name === "utf-16le") return "utf16le";
    return name;
}

// UTF-8 by hand: quickjs-wasi has no TextEncoder. A lone surrogate becomes U+FFFD.
function utf8(text) {
    const bytes = [];
    for (let index = 0; index < text.length; index++) {
        let point = text.codePointAt(index);
        if (point > 0xffff) index++;
        else if (point >= 0xd800 && point <= 0xdfff) point = 0xfffd;
        if (point < 0x80) bytes.push(point);
        else if (point < 0x800) bytes.push(0xc0 | (point >> 6), 0x80 | (point & 63));
        else if (point < 0x10000) bytes.push(0xe0 | (point >> 12), 0x80 | ((point >> 6) & 63), 0x80 | (point & 63));
        else bytes.push(0xf0 | (point >> 18), 0x80 | ((point >> 12) & 63), 0x80 | ((point >> 6) & 63), 0x80 | (point & 63));
    }
    return Uint8Array.from(bytes);
}

function fromUTF8(bytes) {
    let text = "";
    for (let index = 0; index < bytes.length;) {
        const lead = bytes[index];
        const count = lead < 0x80 ? 0 : lead >= 0xf0 ? 3 : lead >= 0xe0 ? 2 : lead >= 0xc0 ? 1 : -1;
        let point = count === 0 ? lead : count === 1 ? lead & 31 : count === 2 ? lead & 15 : lead & 7;
        let valid = count >= 0 && index + count < bytes.length + (count === 0 ? 1 : 0);
        for (let next = 1; valid && next <= count; next++) {
            const byte = bytes[index + next];
            if ((byte & 0xc0) !== 0x80) valid = false;
            else point = (point << 6) | (byte & 63);
        }
        if (!valid) { text += "\ufffd"; index++; continue; }
        text += String.fromCodePoint(point);
        index += count + 1;
    }
    return text;
}

function encode(text, encoding) {
    switch (normalized(encoding)) {
    case "utf8": return utf8(text);
    case "hex": {
        const bytes = new Uint8Array(text.length >> 1);
        for (let index = 0; index < bytes.length; index++) bytes[index] = parseInt(text.substr(index * 2, 2), 16);
        return bytes;
    }
    case "base64":
    case "base64url": {
        const values = [];
        for (let index = 0; index < text.length; index++) {
            const character = text.charAt(index);
            let value = BASE64.indexOf(character);
            if (character === "-") value = 62;
            else if (character === "_") value = 63;
            if (value >= 0) values.push(value);
        }
        const bytes = new Uint8Array(Math.floor(values.length * 3 / 4));
        let at = 0;
        for (let index = 0; index < values.length; index += 4) {
            const chunk = (values[index] << 18) | ((values[index + 1] ?? 0) << 12) | ((values[index + 2] ?? 0) << 6) | (values[index + 3] ?? 0);
            if (at < bytes.length) bytes[at++] = chunk >> 16;
            if (at < bytes.length) bytes[at++] = (chunk >> 8) & 255;
            if (at < bytes.length) bytes[at++] = chunk & 255;
        }
        return bytes;
    }
    case "latin1":
    case "ascii": {
        const bytes = new Uint8Array(text.length);
        for (let index = 0; index < text.length; index++) bytes[index] = text.charCodeAt(index) & 255;
        return bytes;
    }
    case "utf16le": {
        const bytes = new Uint8Array(text.length * 2);
        for (let index = 0; index < text.length; index++) {
            const unit = text.charCodeAt(index);
            bytes[index * 2] = unit & 255;
            bytes[index * 2 + 1] = unit >> 8;
        }
        return bytes;
    }
    default: throw new TypeError(`Unknown encoding: ${encoding}`);
    }
}

function decode(bytes, encoding) {
    switch (normalized(encoding)) {
    case "utf8": return fromUTF8(bytes);
    case "hex": {
        let text = "";
        for (let index = 0; index < bytes.length; index++) text += HEX.charAt(bytes[index] >> 4) + HEX.charAt(bytes[index] & 15);
        return text;
    }
    case "base64":
    case "base64url": {
        const url = normalized(encoding) === "base64url";
        let text = "";
        for (let index = 0; index < bytes.length; index += 3) {
            const count = Math.min(3, bytes.length - index);
            const chunk = (bytes[index] << 16) | ((bytes[index + 1] ?? 0) << 8) | (bytes[index + 2] ?? 0);
            for (let digit = 0; digit < 4; digit++) {
                if (digit > count) { if (!url) text += "="; continue; }
                let character = BASE64.charAt((chunk >> (18 - digit * 6)) & 63);
                if (url && character === "+") character = "-";
                else if (url && character === "/") character = "_";
                text += character;
            }
        }
        return text;
    }
    case "latin1":
    case "ascii": {
        let text = "";
        for (let index = 0; index < bytes.length; index++) text += String.fromCharCode(bytes[index]);
        return text;
    }
    case "utf16le": {
        let text = "";
        for (let index = 0; index + 1 < bytes.length; index += 2) text += String.fromCharCode(bytes[index] | (bytes[index + 1] << 8));
        return text;
    }
    default: throw new TypeError(`Unknown encoding: ${encoding}`);
    }
}

export class Buffer extends Uint8Array {
    static from(value, encodingOrOffset, length) {
        if (typeof value === "string") return Buffer.wrap(encode(value, encodingOrOffset));
        if (value instanceof ArrayBuffer) {
            const offset = encodingOrOffset ?? 0;
            return Buffer.wrap(new Uint8Array(value, offset, length ?? value.byteLength - offset));
        }
        if (value !== null && typeof value === "object" && value.type === "Buffer" && Array.isArray(value.data))
            return Buffer.wrap(Uint8Array.from(value.data));
        return Buffer.wrap(Uint8Array.from(value));
    }

    // The bytes as a Buffer without copying.
    static wrap(bytes) {
        return new Buffer(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    }

    static alloc(size, fill) {
        const buffer = new Buffer(size);
        if (fill !== undefined) buffer.fill(typeof fill === "string" ? fill.charCodeAt(0) : fill);
        return buffer;
    }

    static allocUnsafe(size) {
        return new Buffer(size);
    }

    static isBuffer(value) {
        return value instanceof Buffer;
    }

    static isEncoding(encoding) {
        return ["utf8", "hex", "base64", "base64url", "latin1", "ascii", "utf16le"].includes(normalized(encoding));
    }

    static byteLength(value, encoding) {
        return typeof value === "string" ? encode(value, encoding).length : value.byteLength;
    }

    static concat(list, total) {
        let length = 0;
        for (const item of list) length += item.length;
        const buffer = new Buffer(total ?? length);
        let at = 0;
        for (const item of list) {
            if (at >= buffer.length) break;
            buffer.set(item.length <= buffer.length - at ? item : item.subarray(0, buffer.length - at), at);
            at += item.length;
        }
        return buffer;
    }

    static compare(a, b) {
        return a.compare(b);
    }

    toString(encoding, start, end) {
        return decode(this.subarray(start ?? 0, end ?? this.length), encoding);
    }

    toJSON() {
        return {type: "Buffer", data: Array.from(this)};
    }

    equals(other) {
        return this.compare(other) === 0;
    }

    compare(other) {
        const length = Math.min(this.length, other.length);
        for (let index = 0; index < length; index++) if (this[index] !== other[index]) return this[index] < other[index] ? -1 : 1;
        return this.length === other.length ? 0 : this.length < other.length ? -1 : 1;
    }

    // A view of the same bytes, made without Uint8Array's species lookup.
    subarray(start, end) {
        const clamp = (index, fallback) => {
            if (index === undefined) return fallback;
            const whole = Math.trunc(Number(index)) || 0;
            return whole < 0 ? Math.max(this.length + whole, 0) : Math.min(whole, this.length);
        };
        const from = clamp(start, 0);
        return new Buffer(this.buffer, this.byteOffset + from, Math.max(clamp(end, this.length) - from, 0));
    }

    slice(start, end) {
        return this.subarray(start, end);
    }

    write(text, offset, encoding) {
        const bytes = encode(text, typeof offset === "string" ? offset : encoding);
        const at = typeof offset === "number" ? offset : 0;
        const count = Math.min(bytes.length, this.length - at);
        this.set(bytes.subarray(0, count), at);
        return count;
    }

    copy(target, targetStart, sourceStart, sourceEnd) {
        const part = this.subarray(sourceStart ?? 0, sourceEnd ?? this.length);
        const at = targetStart ?? 0;
        const count = Math.min(part.length, target.length - at);
        target.set(part.subarray(0, count), at);
        return count;
    }

    readUInt8(offset) { return this[offset ?? 0]; }
    readUInt16BE(offset) { const at = offset ?? 0; return (this[at] << 8) | this[at + 1]; }
    readUInt32BE(offset) { const at = offset ?? 0; return ((this[at] << 24) >>> 0) + ((this[at + 1] << 16) | (this[at + 2] << 8) | this[at + 3]); }
    writeUInt8(value, offset) { const at = offset ?? 0; this[at] = value; return at + 1; }
}

export const constants = {MAX_LENGTH: 4294967296, MAX_STRING_LENGTH: 536870888};
export const kMaxLength = constants.MAX_LENGTH;
export default {Buffer, constants, kMaxLength};
