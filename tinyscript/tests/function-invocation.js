function f(add, third) { return this.value + add + third; }
export function main() {
    const proto = Function.prototype;
    if (typeof proto !== "function" || proto() !== undefined || proto.name !== "" || proto.length !== 0 ||
        Object.getPrototypeOf(proto) !== Object.prototype || proto.constructor !== Function) return 1;
    if (Object.getPrototypeOf(f) !== proto || Object.getPrototypeOf(Array.isArray) !== proto ||
        Object.getPrototypeOf(Function) !== proto || !(Array instanceof Function)) return 2;
    const receiver = {value: 20};
    if (f.call(receiver,3,4) !== 27 || f.apply(receiver,{0:3,1:4,length:2}) !== 27) return 3;
    if (Function.prototype.call.call(f,receiver,3,4) !== 27 || Array.isArray.apply(null,[[]]) !== true) return 4;
    if (proto.call.apply(f,[receiver,3,4]) !== 27) return 5;
    function empty() { return this; }
    if (empty.apply(receiver,null) !== receiver || empty.apply(receiver) !== receiver) return 6;
    const inst = proto[Symbol.hasInstance];
    if (inst.name !== "[Symbol.hasInstance]" || inst.length !== 1 || !inst.call(Array,[]) || inst.call({},[])) return 7;
    try { proto.apply.call(42, null, [1]); return 8; } catch (e) { if (e.name !== "TypeError") return 9; }
    try { empty.apply(receiver, "text"); return 10; } catch (e) { if (e.name !== "TypeError") return 11; }
    f.call = (x) => x;
    if (f.call(9) !== 9 || Function.prototype.call.call(f,receiver,3,4) !== 27) return 12;
    return 0;
}
