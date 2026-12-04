export function main() {
    const set = Reflect.set;
    if (set.length !== 3 || set.name !== "set") return 1;
    const target = {value: 1}, receiver = {};
    if (!set(target, "value", 2, receiver) || target.value !== 1 || receiver.value !== 2) return 2;
    Object.preventExtensions(target);
    if (!set(target, "value", 8) || target.value !== 8 || set(target, "new", 0)) return 3;
    if (!set(target, "extra", 3, receiver) || receiver.extra !== 3 || "extra" in target) return 4;
    Object.defineProperty(target, "value", {writable: false});
    if (set(target, "value", 12, receiver) || receiver.value !== 2) return 5;
    const writable = {value: 0};
    Object.defineProperty(receiver, "value", {writable: false});
    if (set(writable, "value", 6, receiver) || receiver.value !== 2) return 6;
    const inheritsReadonly = Object.create(target);
    if (!set(writable, "value", 3, inheritsReadonly) || inheritsReadonly.value !== 3 || target.value !== 8) return 7;
    Object.preventExtensions(receiver);
    if (set(writable, "missing", 3, receiver) || !set(writable, "extra", 0, receiver)) return 8;
    if (set(writable, "value", 3, null) || set(writable, "value", 3, undefined)) return 9;
    const list = [1], key = Symbol("key");
    if (!set(list, 3, 5) || list.length !== 4 || !set(list, "length", 1) || 3 in list) return 10;
    if (!set(list, key, 9) || list[key] !== 9) return 11;
    if (!set(writable, "value", 72, list) || list.value !== 72) return 12;
    const proto = {marker:1}, other = {};
    if (!set({}, "__proto__", proto, other) || Object.getPrototypeOf(other) !== proto) return 13;
    if (!set({}, "__proto__", proto, 4) || !set({}, "__proto__", 0, other)) return 14;
    try { set({}, "__proto__", proto, null); return 15; } catch(e) { if(e.name !== "TypeError") return 16; }
    try { set(other, "__proto__", other); return 17; } catch(e) { if(e.name !== "TypeError") return 18; }
    const re = /a/;
    if (set(re, "source", "b") || re.source !== "a" || set(new Map(), "size", 3)) return 19;
    const holder = Object.create(null);
    if (!set(holder,"__proto__",4) || holder.__proto__ !== 4) return 20;
    try { set(2, "key", 8); return 21; } catch(e) { if(e.name !== "TypeError") return 22; }
    try { set(list, "length", 1.5); return 23; } catch(e) { if(e.name !== "RangeError") return 24; }
    const blocked = [0,1,2,3];
    Object.defineProperty(blocked, "1", {configurable: false});
    if (set(blocked, "length", 0) || blocked.length !== 2 || 2 in blocked || !(1 in blocked)) return 25;
    Object.defineProperty(blocked, "length", {writable: false});
    if (set(blocked, 2, 1) || set(blocked, "length", -1) || !set(blocked, 1, 10)) return 26;
    function F() {}
    if (!set(F, "extra", 3) || F.extra !== 3 || set(F, "name", "f")) return 27;
    return 0;
}
