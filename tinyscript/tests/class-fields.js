let trace = '';
function note(k) { trace += k; return k; }
function family(n) {
    class Parent {
        base = note('b');
        get label() { return this.value; }
        set value(v) { throw 'inherited setter'; }
        static get label() { return this.head; }
    }
    class Session extends Parent {
        [note('k')] = note('f');
        static [note('s')] = note('S');
        static {
            if (this !== Session || typeof this.later !== 'function') throw 12;
            note('B');
            const local = this.later();
            this.head = local;
        }
        static later() { return n; }
        value = n;
        before = super.label;
        static read = super.label;
        visible;
        newTarget = new.target;
        fn = () => this.value;
        static [note('z')] = note('Z');
        constructor() { note('c'); const start = () => super(); start(); note('d'); }
    }
    return Session;
}
export function main() {
    const S = family(7);
    if (trace !== 'kszSBZ' || S.read !== 7 || S.s !== 'S' || S.z !== 'Z') return 1;
    const a = new S(), b = new S();
    if (trace !== 'kszSBZcbfdcbfd' || a.k !== 'f' || a.value !== 7 || a.before !== 7 || a.fn() !== 7) return 2;
    if (a.fn === b.fn || a.fn.name !== 'fn' || a.newTarget !== undefined || !Object.hasOwn(a,'visible')) return 3;
    const flags = Object.getOwnPropertyDescriptor(a,'value');
    if (!flags.enumerable || !flags.configurable || !flags.writable || flags.value !== 7) return 4;
    const sym = Symbol('flag');
    class Base { constructor() { return {x:9}; } }
    class Foreign extends Base { [sym] = this.x; ['__proto__'] = 13; }
    const foreign = new Foreign();
    if (foreign[sym] !== 9 || !Object.hasOwn(foreign, '__proto__') || foreign.__proto__ !== 13) return 5;
    const failure = {};
    let ran = false;
    function late() { ran=true; }
    class Throws { a = 1; b = (() => { throw failure; })(); c = late(); }
    try { new Throws(); return 6; } catch (e) { if (e !== failure || ran) return 7; }
    class None extends Base { missing; }
    if (!Object.hasOwn(new None(), 'missing')) return 8;
    class StaticOnly { static flag = 1; static { this.flag += 2; } }
    if (StaticOnly.flag !== 3 || Object.hasOwn(new StaticOnly(), 'flag')) return 9;
    let saved;
    class Block {
        static { var local = 8; saved = () => local; }
        static { if (typeof local !== 'undefined') throw 10; }
    }
    if (saved() !== 8) return 10;
    class Names {
        inner = class { static seen = this.name; };
        [sym] = class extends Base { static seen = this.name; };
        static [42] = class { static seen = this.name; };
        custom = class { static seen = this.name; static name() { return 100; } };
    }
    const names = new Names();
    if (names.inner.name !== 'inner' || names.inner.seen !== 'inner' || names[sym].seen !== '[flag]') return 11;
    if (Names[42].seen !== '42' || names.custom.seen !== names.custom.name || names.custom.name() !== 100) return 12;
    function make(key) { return class { [key] = key; self = () => this; }; }
    const Red = make('red'), Blue = make('blue');
    const r = new Red(), t = new Blue();
    if (r.red !== 'red' || 'blue' in r || t.blue !== 'blue' || t.self() !== t) return 13;
    class Nonextensible { constructor() { return Object.preventExtensions({}); } }
    class CannotAdd extends Nonextensible { x = 1; }
    try { new CannotAdd(); return 14; } catch(e) { if(e.name !== 'TypeError') return 15; }
    class Skip extends Base { x = late(); constructor() { return {}; } }
    new Skip();
    if (ran) return 16;
    return 0;
}
