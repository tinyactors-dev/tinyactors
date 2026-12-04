function sum(a,b,c) { return this.n+a+b+c; }
function Base(a,b,c) { this.total=a+b+c; this.target=new.target; }
function Other() {}
export function main() {
    const receiver = {n:20};
    const partial = sum.bind(receiver,3);
    const nested = partial.bind({n:99},4);
    if (partial.length !== 2 || nested.length !== 1 || nested.name !== "bound bound sum") return 1;
    if (nested(5) !== 32 || partial.call({n:55}, 4,5) !== 32) return 2;
    if (nested === partial || typeof nested !== "function" || Object.hasOwn(nested,"prototype")) return 3;
    if (Object.getPrototypeOf(nested) !== Function.prototype || !(nested instanceof Function)) return 4;
    const push = Function.prototype.call.bind(Array.prototype.push);
    const list = [];
    if (push(list,20,22) !== 2 || list[1] !== 22) return 5;
    const ownParent = {};
    Object.setPrototypeOf(partial,ownParent);
    const detached = Function.prototype.bind.call(partial, null,4);
    if (Object.getPrototypeOf(detached) !== ownParent || detached(5) !== 32) return 6;
    let err;
    try { Function.prototype.bind.call(null); } catch (e) { err = e; }
    if (!err || err.name !== "TypeError") return 7;
    const pre = Base.bind(receiver, 10).bind(null,20);
    const instance = new pre(12);
    if (instance.total !== 42 || instance.target !== Base || Object.getPrototypeOf(instance) !== Base.prototype) return 8;
    const external = Reflect.construct(pre,[8],Other);
    if (external.total !== 38 || external.target !== Other || Object.getPrototypeOf(external) !== Other.prototype) return 9;
    const A = Array.bind(null,10);
    const arr = new A(20,30);
    if (!Array.isArray(arr) || arr.length !== 3 || arr[2] !== 30 || Object.getPrototypeOf(arr)!==Array.prototype) return 10;
    const arrow = ((a)=>a).bind(null);
    try { new arrow(); return 11; } catch (e) { if (e.name!=="TypeError") return 12; }
    if (!(instance instanceof pre) || external instanceof pre || !(arr instanceof A)) return 13;
    const parent = Base.bind(null,10);
    parent.prototype = Base.prototype;
    class Child extends parent { constructor(b,c) { super(b,c); } }
    const child = new Child(20,12);
    if (child.total !== 42 || child.target !== Child || !(child instanceof Child) || !(child instanceof parent)) return 16;
    const wrappedClass = Child.bind(null,33);
    const derived = new wrappedClass(3);
    if (derived.total !== 46 || derived.target !== Child || Object.getPrototypeOf(derived) !== Child.prototype) return 17;
    const checker = Base.bind(null);
    const outer = checker.bind(null);
    Object.setPrototypeOf(Base, { [Symbol.hasInstance](x) { return this === Base && x === 42 ? "accepted" : ""; } });
    if (!(42 instanceof outer) || (7 instanceof outer)) return 14;
    const check = Function.prototype[Symbol.hasInstance];
    if (check.call(outer,42) !== true || check.call(outer,7) !== false) return 15;
    return 0;
}
