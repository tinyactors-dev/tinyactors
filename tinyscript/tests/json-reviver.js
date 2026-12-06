export function main() {
    const order = [];
    const revived = JSON.parse('{"a":[1,{"b":2}],"c":3}', function (key, value) {
        order.push(key);
        if (key === "c") return undefined;
        if (typeof value === "number") return value * 10;
        return value;
    });
    if (order.join() !== "0,b,1,a,c," || revived.a[0] !== 10 || revived.a[1].b !== 20 || "c" in revived) return 1;
    let holder;
    JSON.parse("[5]", function (key, value) { if (key === "0") holder = this; return value; });
    if (!Array.isArray(holder) || holder[0] !== 5) return 2;
    let root;
    const top = JSON.parse("7", function (key, value) { root = this; return key === "" ? value + 1 : value; });
    if (top !== 8 || Object.keys(root).join() !== "" || root[""] !== 7) return 3;
    const forward = JSON.parse('{"a":1,"b":2}', function (key, value) {
        if (key === "a") this.b = 9;
        return value;
    });
    if (forward.b !== 9) return 4;
    try { JSON.parse("[1]", function () { throw new RangeError("stop"); }); return 5; }
    catch (e) { if (e.name !== "RangeError") return 6; }
    const frozen = JSON.parse('{"a":1}', function (key, value) {
        if (key === "a") { Object.freeze(this); return 2; }
        return value;
    });
    if (frozen.a !== 1) return 7;
    const kept = JSON.parse('[1,2]', function (key, value) {
        if (key === "0") Object.defineProperty(this, "1", {value: 4, configurable: false});
        return key === "1" ? undefined : value;
    });
    if (kept[1] !== 4) return 8;
    if (JSON.parse("[1]", null)[0] !== 1 || JSON.parse("[1]", 3)[0] !== 1) return 9;
    const reviver = (key, value) => typeof value === "string" ? value.toUpperCase() : value;
    if (JSON.parse('["x",{"y":"z"}]', reviver).join() !== "X,[object Object]") return 10;
    // A proxy the reviver puts in place is walked through its traps: IsArray, length (converted) and its elements.
    const handle = Proxy.revocable([], {});
    handle.revoke();
    try { JSON.parse('[null,null]', function () { this[1] = handle.proxy; }); return 11; }
    catch (e) { if (!(e instanceof TypeError)) return 11; }
    const reads = [];
    const empty = new Proxy(["a"], { get: (t, k) => { reads.push(String(k)); return k === "length" ? { valueOf: () => 0 } : t[k]; } });
    const revived2 = JSON.parse('[0,0]', function (key, value) {
        if (key === "0") this[1] = empty;
        return value;
    });
    if (reads.join() !== "length" || revived2[1] !== empty) return 12;
    return 0;
}
