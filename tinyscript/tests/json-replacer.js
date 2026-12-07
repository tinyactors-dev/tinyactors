export function main() {
    const calls = [];
    const text = JSON.stringify({a: 1, b: [2, {c: 3}], d: undefined}, function (key, value) {
        calls.push(key);
        return typeof value === "number" ? value + 1 : value;
    });
    if (text !== '{"a":2,"b":[3,{"c":4}]}' || calls.join() !== ",a,b,0,1,c,d") return 1;
    let holder;
    JSON.stringify([7], function (key, value) { if (key === "0") holder = this; return value; });
    if (!Array.isArray(holder) || holder[0] !== 7) return 2;
    if (JSON.stringify(1, () => undefined) !== undefined) return 3;
    if (JSON.stringify({a: 1, b: 2}, (key, value) => key === "a" ? undefined : value) !== '{"b":2}') return 4;
    if (JSON.stringify([1], (key, value) => key === "0" ? undefined : value) !== "[null]") return 5;
    const dated = {toJSON(key) { return "at " + key; }};
    if (JSON.stringify({when: dated}) !== '{"when":"at when"}' || JSON.stringify(dated) !== '"at "') return 6;
    if (JSON.stringify([dated]) !== '["at 0"]') return 7;
    const inherited = Object.create({toJSON() { return 5; }});
    if (JSON.stringify({x: inherited}) !== '{"x":5}') return 8;
    const order = [];
    JSON.stringify({a: {toJSON() { order.push("toJSON"); return 1; }}}, (key, value) => { order.push("replace " + key); return value; });
    if (order.join() !== "replace ,toJSON,replace a") return 9;
    if (JSON.stringify(new Boolean(false)) !== "false" || JSON.stringify({k: new Number(3)}, (k, v) => v) !== '{"k":3}') return 10;
    const str = new String("s");
    str.toJSON = function () { return null; };
    if (JSON.stringify({key: str}) !== '{"key":null}') return 11;
    const getter = {get key() { return "g"; }, other: 1};
    if (JSON.stringify(getter) !== '{"key":"g","other":1}') return 12;
    try { JSON.stringify({get key() { throw new RangeError("stop"); }}); return 13; }
    catch (e) { if (e.name !== "RangeError") return 14; }
    const cycle = {};
    cycle.self = {toJSON() { return cycle; }};
    try { JSON.stringify(cycle); return 15; } catch (e) { if (e.name !== "TypeError") return 16; }
    try { JSON.stringify([1], () => { throw new RangeError("replacer"); }); return 17; }
    catch (e) { if (e.name !== "RangeError") return 18; }
    if (JSON.stringify({a: [1, {b: 2}]}, (k, v) => v, 2) !== '{\n  "a": [\n    1,\n    {\n      "b": 2\n    }\n  ]\n}') return 19;
    if (JSON.stringify({a: 1, b: {}, c: []}, (k, v) => v, "--") !== '{\n--"a": 1,\n--"b": {},\n--"c": []\n}') return 20;
    if (JSON.stringify({b: 1, a: 2, c: 3}, ["a", "b", "a", new String("c"), {}]) !== '{"a":2,"b":1,"c":3}') return 21;
    const list = ["b"];
    if (JSON.stringify({a: 1, b: 2}, list) !== '{"b":2}' || JSON.stringify({1: 1, 2: 2}, [new Number(2)]) !== '{"2":2}') return 22;
    if (JSON.stringify({a: 1}, null, new Number(1)) !== '{\n "a": 1\n}' || JSON.stringify([1], null, new String("ab")) !== "[\nab1\n]") return 23;
    BigInt.prototype.toJSON = function () { return this.toString() + "n"; };
    if (JSON.stringify({big: 5n}) !== '{"big":"5n"}') return 24;
    delete BigInt.prototype.toJSON;
    try { JSON.stringify(1n); return 25; } catch (e) { if (e.name !== "TypeError") return 26; }
    if (JSON.stringify({f() {}, s: Symbol("x"), raw: JSON.rawJSON("1e3")}, (k, v) => v) !== '{"raw":1e3}') return 27;
    if (JSON.stringify(" \ud800", (k, v) => v) !== '" \\ud800"') return 28;
    if (JSON.stringify([NaN, -0, Infinity], (k, v) => v) !== "[null,0,null]") return 29;
    // An order with a toJSON beside plain parts: the plain parts serialized whole, indented to their depth.
    const placed = {toJSON(key) { return "at:" + key; }};
    const invoice = {id: 3, placed, lines: [{sku: "a", qty: [1, 2]}], customer: {name: "n", address: {city: "c"}}};
    if (JSON.stringify(invoice, null, 2) !==
        '{\n  "id": 3,\n  "placed": "at:placed",\n  "lines": [\n    {\n      "sku": "a",\n      "qty": [\n        1,\n        2\n      ]\n    }\n  ],\n  "customer": {\n    "name": "n",\n    "address": {\n      "city": "c"\n    }\n  }\n}') return 30;
    const steps = [];
    JSON.stringify({total: {get amount() { steps.push("get"); return 1; }, toJSON() { steps.push("toJSON"); return this; }}},
        (k, v) => { steps.push("replace:" + k); return v; });
    if (steps.join() !== "replace:,toJSON,replace:total,get,replace:amount,replace:toJSON") return 31;
    const back = {again: null}, loop = {toJSON() { return back; }};
    back.again = loop;
    try { JSON.stringify({loop}); return 32; } catch (e) { if (!(e instanceof TypeError)) return 32; }
    // The replacer array read by Get (a proxy's traps, a getter element); its String objects and a
    // Number object space converted by their own toString and valueOf.
    const columns = new Proxy(["total", "id"], {});
    if (JSON.stringify({id: 7, total: 3, note: "n"}, columns) !== '{"total":3,"id":7}') return 33;
    const late = ["id"];
    Object.defineProperty(late, "1", {get() { return "total"; }});
    if (JSON.stringify({id: 7, total: 3}, late) !== '{"id":7,"total":3}') return 34;
    const label = new String("x"), width = new Number(9);
    label.toString = () => "total";
    width.valueOf = () => 1;
    if (JSON.stringify({id: 7, total: 3}, [label]) !== '{"total":3}' || JSON.stringify({total: 3}, null, width) !== '{\n "total": 3\n}') return 35;
    const revoked = Proxy.revocable([], {});
    revoked.revoke();
    try { JSON.stringify({}, revoked.proxy); return 36; } catch (e) { if (!(e instanceof TypeError)) return 36; }
    return 0;
}
