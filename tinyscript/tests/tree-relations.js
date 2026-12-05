// typeof of every kind of name and the in operator, in functions the tree lowering takes: a global no
// binding declares is "undefined" without a ReferenceError; in asks HasProperty and throws a TypeError
// for a right side that is not an object; delete removes a property, through parentheses too, and of any
// other expression evaluates it and is true.
let top = 1;
function local(v) { return typeof v; }
function cell(v) { const f = () => typeof v; return f(); }
function module() { return typeof top; }
function missing() { return typeof nothingHere + "," + typeof undefined + "," + typeof NaN + "," + typeof Math + "," + typeof globalThis; }
function later() { globalThis.addedLater = 5; return typeof addedLater; }
function has(k, o) { return k in o; }
function refused(k, o) { try { return k in o; } catch (e) { return e.name; } }
function removed(o) { const r = delete o.note; return r + "," + ("note" in o) + "," + delete (o.id) + "," + ("id" in o); }
function deep(o) { delete o.customer.tier; return JSON.stringify(o); }
function other() { let n = 0; const r = delete (n = n + 1, 5); return r + "," + n; }
function fixed(o) { try { delete o.length; return "deleted"; } catch (e) { return e.name; } }
export function main() {
    if (local(1) + cell("s") + module() !== "numberstringnumber") return 1;
    if (missing() !== "undefined,undefined,number,object,object") return 2;
    if (later() !== "number") return 3;
    const order = {status: "open"};
    if (!has("status", order) || has("total", order) || !has("toString", order) || !(2 in {2: 0})) return 4;
    if (refused("a", 5) !== "TypeError" || refused("a", null) !== "TypeError" || refused("a", "text") !== "TypeError") return 5;
    if (removed({note: "x", id: 1}) !== "true,false,true,false") return 6;
    if (deep({customer: {name: "Ada", tier: 2}}) !== "{\"customer\":{\"name\":\"Ada\"}}") return 7;
    if (other() !== "true,1") return 8;
    if (fixed("text") !== "TypeError") return 9;
    return 0;
}
