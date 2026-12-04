function top(a, b) { return a + b; }
function factory(x) { return function Inner(y) { return x + y; }; }
export function main() {
    if (top.length !== 2 || top.name !== "top" || top.prototype.constructor !== top) return 1;
    if (String(Object.getOwnPropertyNames(top)) !== "length,name,prototype" || Object.keys(top).length) return 2;
    const a = factory(3), b = factory(7);
    if (a.name !== "Inner" || a.length !== 1 || a.prototype === b.prototype || a.prototype.constructor !== a || b.prototype.constructor !== b) return 3;
    a.prototype.answer = 42;
    if (b.prototype.answer !== undefined || a(2) !== 5) return 4;
    a.prototype = 37;
    const symbol = Symbol("private");
    a.tag = 5; a[symbol] = b;
    const clone = {...a};
    if (a.prototype !== 37 || clone.tag !== 5 || clone[symbol] !== b || Object.hasOwn(clone,"prototype")) return 5;
    if (String(Object.keys(a)) !== "tag" || a.propertyIsEnumerable("prototype") || !a.propertyIsEnumerable(symbol)) return 6;
    const arr = x => x, obj = {method(y){ return y; }};
    if (Object.hasOwn(arr,"prototype") || Object.hasOwn(obj.method,"prototype") || arr.length !== 1) return 7;
    try { a.length = 99; return 8; } catch (e) { if (e.name !== "TypeError") return 9; }
    try { a.name = "new"; return 10; } catch (e) { if (e.name !== "TypeError") return 11; }
    return 0;
}

export function retained() {
    top.tag = "static";
    const closure = factory(10);
    closure.prototype.payload = {value: 32};
    return closure.prototype;
}
export function surviving(proto) {
    return proto.constructor.prototype === proto && proto.constructor(proto.payload.value) === 42 &&
           top.tag === "static" ? 1 : 0;
}
export function staticOnly() { return top.tag === "static" ? 1 : 0; }
