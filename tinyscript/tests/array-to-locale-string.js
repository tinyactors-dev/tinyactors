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
    return 0;
}
