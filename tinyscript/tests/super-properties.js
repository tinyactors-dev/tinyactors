class Base {
    label() { return this.name; }
    static current() { return this; }
}
class Derived extends Base {
    constructor(name) { super(); this.name = name; this.seen = super.label(); }
    direct() { return super.label(); }
    computed(key) { return super[key](); }
    parenthesized() { return (super.label)(); }
    deferred() { return () => super.label(); }
    static current() { return super.current(); }
}
export function main() {
    const d = new Derived('local');
    if (d.direct() !== 'local' || d.seen !== 'local' || d.computed('label') !== 'local' || d.parenthesized() !== 'local') return 1;
    const other = {name:'borrowed', method:d.direct};
    if (other.method() !== 'borrowed' || Reflect.apply(d.deferred, other, [])() !== 'borrowed') return 2;
    class Grandchild extends Derived {}
    if (Grandchild.current() !== Grandchild || Derived.current() !== Derived) return 3;
    const prototype = {label() { return this.name + ' again'; }};
    Object.setPrototypeOf(Derived.prototype, prototype);
    if (other.method() !== 'borrowed again') return 4;
    const parent = {mark() { return this.n; }};
    const replacement = {mark() { return this.n+1; }};
    const o = {__proto__:parent, n:5, read(key) { return super[key()](); }};
    function replace() { Object.setPrototypeOf(o, replacement); return 'mark'; }
    if (o.read(replace) !== 6) return 5;
    let calls = 0; function key() { calls++; return 'label'; }
    class Early extends Base { constructor() { try { super[key()]; } catch(e) { if(e.name === 'ReferenceError') calls+=2; } super(); } }
    new Early();
    if (calls !== 2) return 6;
    const carried = {fn: Derived.current.bind(Derived)};
    if (carried.fn() !== Derived) return 12;
    const del = { erase(k) { return delete super[k()]; } };
    try { del.erase(key); return 13; } catch (e) { if(e.name !== 'ReferenceError' || calls !== 3) return 14; }
    const parentValue = {value:4};
    const holder = {__proto__:parentValue, add(x) { return (super.value) += x; }, set(key, v) { return super[key] = v; }};
    const foreign = {value:99};
    if (Reflect.apply(holder.add, foreign, [3]) !== 7 || foreign.value !== 7 || parentValue.value !== 4) return 8;
    Object.defineProperty(parentValue, 'locked', {value:1});
    try { holder.set('locked',22); return 9; } catch(e) { if(e.name !== 'TypeError') return 10; }
    if (holder.set('newKey', null) !== null || !Object.hasOwn(holder, 'newKey') || Object.hasOwn(parentValue,'newKey')) return 11;
    let reads = 0;
    Object.defineProperty(parentValue, 'v', {
        get: function() { reads++; return this.value; },
        set: function(n) { this.value = n * 2; return 100; }
    });
    const accessor = {__proto__:parentValue, read() { return super.v; }, add(n) { return super.v += n; }};
    if (Reflect.apply(accessor.read, foreign, []) !== 7 || reads !== 1) return 15;
    if (Reflect.apply(accessor.add, foreign, [2]) !== 9 || foreign.value !== 18 || parentValue.value !== 4 || reads !== 2) return 16;
    const sym = Symbol('value');
    const obj = { [sym]: 7 };
    const q = {__proto__: obj, read() { return super[sym]; } };
    if (q.read() !== 7) return 7;
    Object.setPrototypeOf(q,null);
    try { q.read(); } catch(e) { return e.name === 'TypeError' ? 0 : 9; }
    return 8;
}
