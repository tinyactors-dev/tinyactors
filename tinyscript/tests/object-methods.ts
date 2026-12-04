export function main() {
    const p = {tag: true, [Symbol.toStringTag]: "Policy"};
    const r = {__proto__: p};
    if (String(p) !== "[object Policy]" || r.toString() !== "[object Policy]" || !Number.isNaN(Number(p))) return 1;
    if (r.valueOf() !== r || p.hasOwnProperty("tag") !== true || r.hasOwnProperty("tag") !== false || p.isPrototypeOf(r) !== true) return 2;
    if (r.toString !== Object.prototype.toString || typeof r.toString !== "function" || !r.valueOf) return 3;
    if (Object.hasOwn(r, "__proto__") || !Object.hasOwn(Object.prototype,"__proto__") || r.__proto__ !== p) return 4;
    r.__proto__ = {other:1}; if (r.other !== 1 || r.tag !== undefined || !("__proto__" in r)) return 5;
    r.__proto__ = 7; if (r.other !== 1) return 6;
    const c = {valueOf: Object.prototype.hasOwnProperty, undefined: 5};
    if (c + 1 !== 2 || Number(c) !== 1 || BigInt(c) !== 1n || String(c) !== "[object Object]") return 7;
    const d = {[Symbol.toPrimitive]: Object.prototype.hasOwnProperty, "default": true, string:true};
    if (String(d) !== "true" || d + 2 !== 3 || Number(d) !== 0 || String([p,r,d]) !== "[object Policy],[object Object],true") return 8;
    const e = {["__proto__"]:0}; e.__proto__ = p;
    if (e.__proto__ !== p || Object.getPrototypeOf(e) !== Object.prototype) return 9;
    const args = [1]; if (p.valueOf(args.push(2),args.push(3)) !== p || args.length !== 3) return 10;
    const key = "hasOwnProperty";
    if (p[key](p["valueOf"]().tag ? "tag" : "") !== true || r["toString"]() !== "[object Object]") return 11;
    const captured = {method:Object.prototype.valueOf};
    if (captured.method(captured.method = 0) !== captured || captured.method !== 0) return 12;
    const nickname = {[Symbol.toStringTag]:"retry", toString:undefined, valueOf:Object.prototype.toString};
    if (nickname + 1 !== "[object retry]1" || 1 + nickname !== "1[object retry]") return 13;
    return 0;
}
