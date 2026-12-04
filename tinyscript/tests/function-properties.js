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
    function Parent(a,b,c) {}
    function Ctor() {}
    Ctor.prototype = Parent;
    const instance = new Ctor();
    if (instance.length !== 3 || instance.name !== "Parent" || instance.prototype !== Parent.prototype) return 12;
    return names();
}

export function retained() {
    top.tag = "static";
    const closure = factory(10);
    closure.prototype.payload = {value: 32};
    const increment = 2;
    const combine = function(part) { return this.value + part.n + increment; };
    closure.prototype.bound = combine.bind({value: 20}, {n: 20});
    closure.prototype.bound.back = closure.prototype;
    closure.prototype.iteration = [{count: 19}].values().next();
    return closure.prototype;
}
export function surviving(proto) {
    return proto.constructor.prototype === proto && proto.constructor(proto.payload.value) === 42 &&
           proto.bound.back === proto && proto.bound() === 42 &&
           proto.iteration.value.count === 19 && proto.iteration.done === false &&
           top.tag === "static" ? 1 : 0;
}
export function staticOnly() { return top.tag === "static" ? 1 : 0; }
export function names() {
    const arrow = (x => x);
    let binding;
    binding = function () {return binding;};
    const original = binding;
    binding = 4;
    if (arrow.name !== "arrow" || original.name !== "binding" || original() !== 4) return 1;
    const obj = {entry: ()=>0, listen(){}, "sp ace": function(){}, 123(){}};
    if (obj.entry.name !== "entry" || obj.listen.name !== "listen" || obj["sp ace"].name !== "sp ace" || obj[123].name !== "123") return 2;
    const symbol = Symbol("connected"), empty = Symbol(""), noDescription = Symbol();
    let calls = 0;
    function next() { ++calls; return symbol; }
    const dynamic = {[next()](x){ return x; }, [empty]: (function(){}), [noDescription]: x=>x, ["other"]:function Explicit(){}};
    if (calls !== 1 || dynamic[symbol].name !== "[connected]" || dynamic[empty].name !== "[]" ||
        dynamic[noDescription].name !== "" || dynamic.other.name !== "Explicit") return 3;
    const anonymous = true ? (()=>1) : (()=>0);
    obj.field = function(){};
    return anonymous.name === "" && obj.field.name === "" ? 0 : 4;
}
