export function main() {
    const method = Array.prototype.toLocaleString;
    if (typeof method !== "function" || method.length !== 0 || method.name !== "toLocaleString") return 1;
    const calls = [];
    const item = {toLocaleString() { calls.push(this === item); return "it"; }};
    if ([1, null, undefined, "s", item].toLocaleString() !== "1,,,s,it" || calls.join() !== "true") return 2;
    if (method.call({length: 2, 0: "x", 1: "y"}) !== "x,y") return 3;
    try { [{toLocaleString: 1}].toLocaleString(); return 4; } catch (e) { if (e.name !== "TypeError") return 5; }
    if (({}).toLocaleString() !== "[object Object]") return 6;
    const own = {toString() { return "own"; }};
    if (own.toLocaleString() !== "own" || Object.prototype.toLocaleString.length !== 0) return 7;
    // Invoke(this, "toString"): a getter, a proxy's trap and a primitive this, and GetV's TypeError.
    const read = {get toString() { return () => "read:" + typeof this; }};
    const trapped = new Proxy({}, {get: (target, key) => key === "toString" ? () => "trapped" : undefined});
    if (Object.prototype.toLocaleString.call(read) !== "read:object" || Object.prototype.toLocaleString.call(trapped) !== "trapped" ||
        Object.prototype.toLocaleString.call(7) !== "7") return 8;
    try { Object.prototype.toLocaleString.call(undefined); return 9; } catch (e) { if (!(e instanceof TypeError)) return 9; }
    try { Object.prototype.toLocaleString.call({toString: 1}); return 10; } catch (e) { if (!(e instanceof TypeError)) return 10; }
    return 0;
}
