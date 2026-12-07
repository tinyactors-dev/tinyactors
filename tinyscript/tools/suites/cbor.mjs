// CBOR as host protocol version 2 carries it (spec/host-protocol-v2.xml): frames and the values of
// the value table. undefined is simple value 23, a BigInt tags 2 and 3, bytes a Uint8Array, a map a
// plain object with text keys.

export function decode(bytes) {
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    let at = 0;
    const length = (info) => {
        if (info < 24) return info;
        if (info === 24) return view.getUint8(at++);
        if (info === 25) { const v = view.getUint16(at); at += 2; return v; }
        if (info === 26) { const v = view.getUint32(at); at += 4; return v; }
        if (info === 27) {
            const v = view.getBigUint64(at);
            at += 8;
            return v <= BigInt(Number.MAX_SAFE_INTEGER) ? Number(v) : v;
        }
        throw new Error(`CBOR length ${info}`);
    };
    const half = (bits) => {
        const exponent = (bits >> 10) & 31, fraction = bits & 1023, sign = bits >> 15 ? -1 : 1;
        if (exponent === 0) return sign * fraction * 2 ** -24;
        if (exponent === 31) return fraction ? NaN : sign * Infinity;
        return sign * (1 + fraction / 1024) * 2 ** (exponent - 15);
    };
    const item = () => {
        const head = view.getUint8(at++), major = head >> 5, info = head & 31;
        switch (major) {
        case 0: return length(info);
        case 1: { const n = length(info); return typeof n === 'bigint' ? -1n - n : -1 - n; }
        case 2: { const n = length(info); const b = bytes.slice(at, at + n); at += n; return b; }
        case 3: { const n = length(info); const s = new TextDecoder().decode(bytes.subarray(at, at + n)); at += n; return s; }
        case 4: { const n = length(info); const a = []; for (let i = 0; i < n; i++) a.push(item()); return a; }
        case 5: {
            const n = length(info), o = {};
            for (let i = 0; i < n; i++) { const k = item(); o[k] = item(); }
            return o;
        }
        case 6: {
            const tag = length(info), value = item();
            if (tag === 2 || tag === 3) {
                let n = 0n;
                for (const byte of value) n = (n << 8n) | BigInt(byte);
                return tag === 2 ? n : -1n - n;
            }
            return value;
        }
        case 7:
            if (info === 20) return false;
            if (info === 21) return true;
            if (info === 22) return null;
            if (info === 23) return undefined;
            if (info === 25) { const v = half(view.getUint16(at)); at += 2; return v; }
            if (info === 26) { const v = view.getFloat32(at); at += 4; return v; }
            if (info === 27) { const v = view.getFloat64(at); at += 8; return v; }
        }
        throw new Error(`CBOR head ${head}`);
    };
    return item();
}

export function encode(value) {
    const bytes = [];
    const head = (major, n) => {
        if (n < 24) bytes.push((major << 5) | n);
        else if (n < 256) bytes.push((major << 5) | 24, n);
        else if (n < 65536) bytes.push((major << 5) | 25, n >> 8, n & 255);
        else if (n < 2 ** 32) bytes.push((major << 5) | 26, n >>> 24, (n >> 16) & 255, (n >> 8) & 255, n & 255);
        else {
            bytes.push((major << 5) | 27);
            const big = BigInt(n);
            for (let i = 7; i >= 0; i--) bytes.push(Number((big >> BigInt(8 * i)) & 255n));
        }
    };
    const text = (s) => {
        const utf8 = new TextEncoder().encode(s);
        head(3, utf8.length);
        for (const b of utf8) bytes.push(b);
    };
    const item = (v, depth) => {
        if (depth > 64) throw new Error('a value nested too deep for CBOR');
        if (v === undefined) bytes.push(0xf7);
        else if (v === null) bytes.push(0xf6);
        else if (v === false) bytes.push(0xf4);
        else if (v === true) bytes.push(0xf5);
        else if (typeof v === 'number') {
            if (Number.isInteger(v) && v >= 0 && v <= Number.MAX_SAFE_INTEGER && !Object.is(v, -0)) head(0, v);
            else if (Number.isInteger(v) && v < 0 && v >= -Number.MAX_SAFE_INTEGER) head(1, -1 - v);
            else {
                const b = new Uint8Array(8);
                new DataView(b.buffer).setFloat64(0, v);
                bytes.push(0xfb, ...b);
            }
        } else if (typeof v === 'bigint') {
            const negative = v < 0n;
            let n = negative ? -1n - v : v;
            const magnitude = [];
            while (n > 0n) { magnitude.unshift(Number(n & 255n)); n >>= 8n; }
            head(6, negative ? 3 : 2);
            head(2, magnitude.length);
            bytes.push(...magnitude);
        } else if (typeof v === 'string') text(v);
        else if (v instanceof Uint8Array || ArrayBuffer.isView(v)) {
            const b = new Uint8Array(v.buffer, v.byteOffset, v.byteLength);
            head(2, b.length);
            for (const x of b) bytes.push(x);
        } else if (v instanceof ArrayBuffer) item(new Uint8Array(v), depth);
        else if (Array.isArray(v)) {
            head(4, v.length);
            for (const x of v) item(x, depth + 1);
        } else if (typeof v === 'object') {
            const keys = Object.keys(v).filter((k) => v[k] !== undefined && typeof v[k] !== 'function');
            head(5, keys.length);
            for (const k of keys) { text(k); item(v[k], depth + 1); }
        } else throw new Error(`a ${typeof v} has no CBOR form`);
    };
    item(value, 0);
    return Uint8Array.from(bytes);
}
