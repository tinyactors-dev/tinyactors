// for...in: own and inherited enumerable string keys, integer keys
// ascending, then strings in insertion order, then up the prototype chain;
// shadowed, non-enumerable and deleted keys are skipped. Prints 0.
let failures = 0;
const proto = { inherited: 1, shadowed: 2 };
const o = Object.create(proto);
o.b = 1; o[2] = 1; o.a = 1; o[1] = 1; o.shadowed = 3;
Object.defineProperty(o, "hidden", { value: 1, enumerable: false });
Object.defineProperty(proto, "hidden", { value: 1, enumerable: true });
let seen = "";
for (const k in o) seen += k + ",";
if (seen !== "1,2,b,a,shadowed,inherited,") failures += 1;
seen = "";
for (var v in o) { if (v === "b") delete o.a; seen += v + ","; }
if (seen !== "1,2,b,shadowed,inherited," || v !== "inherited") failures += 2;
let count = 0;
for (const k in null) count++;
for (const k in undefined) count++;
if (count !== 0) failures += 4;
seen = "";
for (const k in "ab") seen += k;
if (seen !== "01") failures += 8;
let last;
for (last in { x: 1, y: 2 }) {}
if (last !== "y") failures += 16;
const fns = [];
for (let k in { p: 1, q: 2 }) fns.push(() => k);
if (fns[0]() + fns[1]() !== "pq") failures += 32;
function counted(object) {
    let c = 0;
    for (var key in object) {
        if (key === "stop") break;
        if (key === "skip") continue;
        c++;
    }
    return c;
}
if (counted({ a: 1, skip: 1, b: 1, stop: 1, d: 1 }) !== 2) failures += 64;
console.log(failures);
