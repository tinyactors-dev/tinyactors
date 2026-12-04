function Target(x, y) { return {target: new.target, value: x + y}; }
function Closure() { return () => new.target; }
function Nested() { return () => () => new.target; }
function Factory() {
    return function Inner() { return () => new.target; };
}
function Outer() {
    return {own: new.target, called: Closure(), constructed: new Closure()};
}
function Wide(a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p) { return {target: new.target, last: p}; }
export function main() {
    if (Target(2, 4).target !== undefined || new Target(2, 4).target !== Target) return 1;
    const methods = {C: Target};
    const alias = methods.C;
    if (methods.C(1, 2).target !== undefined || new methods["C"](1, 2).target !== alias) return 2;
    Target.prototype.constructor = Closure;
    if ((new alias).target !== Target || alias.length !== 2) return 3;
    const constructed = new Closure();
    const called = Closure();
    if (constructed() !== Closure || called() !== undefined) return 4;
    const middle = new Nested();
    if (middle()() !== Nested || Nested()()() !== undefined) return 5;
    const A = Factory();
    const B = Factory();
    if (A === B || new A()() !== A || new B()() !== B || A()() !== undefined) return 6;
    const outer = new Outer();
    if (outer.own !== Outer || outer.called() !== undefined || outer.constructed() !== Closure) return 7;
    const result = new Wide(1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16);
    if (Wide.length !== 16 || result.last !== 16 || result.target !== Wide) return 8;
    const object = { own() { return () => new.target; } };
    if (object.own()() !== undefined) return 9;
    return 0;
}
