// Assignment whose target is a pattern: names, members and nested patterns,
// defaults and rest, the value of the assignment, and the order in which a
// member's reference is evaluated. Returns 0 when every check holds.
let log = "";
const order = { get k() { log += "k"; return "k"; } };
function source() { log += "v"; return [1]; }
function swap() { let a = 1, b = 2; [a, b] = [b, a]; return a * 10 + b; }
function nested() { let a, b, c; const r = [a = 5, [b], { c }] = [undefined, [2], { c: 3 }]; return r.length * 1000 + a * 100 + b * 10 + c; }
function members() { const o = {}; ({ x: o.x, y: o["y"], ...o.rest } = { x: 1, y: 2, z: 3 }); return o.x + o.y + o.rest.z; }
function rest() { let head, tail; [head, ...tail] = "abc"; return head + tail.join(""); }
function readOnly() { const c = 1; try { [c] = [2]; } catch (e) { return e instanceof TypeError ? 0 : 1; } return 2; }
function widened() { let n = 0; [n] = ["s"]; return n; }
function referenceFirst() { const o = {}; [o[order.k]] = source(); return log + o.k; }
export function main() {
    if (swap() !== 21) return 1;
    if (nested() !== 3523) return 2;
    if (members() !== 6) return 3;
    if (rest() !== "abc") return 4;
    if (readOnly() !== 0) return 5;
    if (widened() !== "s") return 6;
    if (referenceFirst() !== "vk1") return 7;
    let x;
    0, [x] = [4];
    if (x !== 4) return 8;
    return 0;
}
