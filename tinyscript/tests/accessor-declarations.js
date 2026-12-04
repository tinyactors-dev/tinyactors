export function main() {
    let calls = 0;
    const value = Symbol('value');
    function computed() { ++calls; return value; }
    const base = { get version() { return this.tag; }, set version(n) { this.tag = n; } };
    const o = {
        __proto__:base, tag:3,
        get [computed()]() { return super.version + 1; },
        set [value](n) { super.version = n + 2; },
        get() { return 7; }, set(n) { return n; },
        get __proto__() { return 'own'; }
    };
    if (calls !== 1 || o[value] !== 4 || o.get() !== 7 || o.set(10) !== 10 || o.__proto__ !== 'own') return 1;
    o[value] = 5;
    if (o.tag !== 7 || Object.getPrototypeOf(o) !== base) return 2;
    const d = Object.getOwnPropertyDescriptor(o, value);
    if (!d.configurable || !d.enumerable || 'writable' in d || d.get.name !== 'get [value]' || d.set.name !== 'set [value]') return 3;
    if (d.get.length !== 0 || d.set.length !== 1 || d.get.call({tag:8}) !== 9) return 4;
    class Slot { get size() { return this.n; } set size(n) { this.n = n; } }
    class Connection extends Slot {
        get size() { return super.size + 1; }
        set size(n) { super.size = n*2; }
        static get [value]() { return this; }
        static set [value](n) { this.count = n; }
    }
    const c = new Connection();
    c.size = 10;
    if (c.n !== 20 || c.size !== 21 || Connection[value] !== Connection) return 5;
    Connection[value] = 12;
    if (Connection.count !== 12 || Object.getOwnPropertyDescriptor(Connection.prototype, 'size').enumerable) return 6;
    const duplicate = {get x() {return 1;}, set x(n) {this.v=n;}, get x() {return 2;}};
    duplicate.x=5;
    if (duplicate.x !== 2 || duplicate.v !== 5) return 7;
    const dataLast = {get k(){return 1;}, k:2}; dataLast.k=3;
    if (dataLast.k !== 3 || !Object.getOwnPropertyDescriptor(dataLast,'k').writable) return 8;
    class Mix { get k(){return 1;} k(){return 2;} static name(){return 9;} }
    const m = new Mix();
    m.k=3;
    if (m.k !== 3 || Mix.name()!==9) return 9;
    const getterOnly = {p:5, get p(){return 6;}};
    const setterOnly = {set p(v){this.v=v;}};
    if (getterOnly.p!==6 || setterOnly.p!==undefined || Object.getOwnPropertyDescriptor(getterOnly,'p').set!==undefined) return 10;
    return 0;
}
