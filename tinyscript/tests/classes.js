class Parcel {
    constructor(value) { this.value = value; this.target = new.target; }
    read() { return this.value; }
    static kind() { return this.name; }
}
export function main() {
    const parcel = new Parcel(6);
    if (!(parcel instanceof Parcel) || parcel.read() !== 6 || Parcel.kind() !== "Parcel" || parcel.target !== Parcel) return 1;
    if (Parcel.length !== 1 || Parcel.prototype.constructor !== Parcel) return 2;
    if (Object.keys(Parcel).length || Object.keys(Parcel.prototype).length || Reflect.ownKeys(Parcel.prototype).length !== 2) return 3;
    let caught = false;
    try { Reflect.apply(Parcel, parcel, [9]); } catch (e) { caught = e.name === 'TypeError'; }
    if (!caught || parcel.read() !== 6) return 4;
    class Default { getSelf() { return Default; } }
    const original = Default;
    Default = 1;
    if ((new original()).getSelf() !== original) return 5;
    let events = '';
    function key(name) { events = events + name; return name; }
    const marker = Symbol('observe');
    const C = class Inner {
        [key('x')]() { return Inner; }
        static [key('y')]() { return this; }
        [marker]() { return 7; }
    };
    if (C.name !== 'Inner' || events !== 'xy' || typeof Inner !== 'undefined') return 6;
    if (C.y() !== C || (new C()).x() !== C || C.prototype[marker].name !== '[observe]') return 7;
    let count = 0;
    try { C(); } catch (e) { if (e.name === 'TypeError') count++; }
    try { const method = C.prototype.x; new method(); } catch (e) { if (e.name === 'TypeError') count++; }
    try { const shadow = class shadow { [shadow]() {} }; } catch (e) { if (e.name === 'ReferenceError') count++; }
    try { { void Before; class Before {} } } catch (e) { if (e.name === 'ReferenceError') count++; }
    try { class S { static ['prototype']() {} } } catch (e) { if (e.name === 'TypeError') count++; }
    if (count !== 5) return 8;
    const anon = class {};
    const build = () => class {};
    if (anon.name !== 'anon' || build() === build() || build().prototype === build().prototype) return 9;
    const inner = class Named { static rename() { Named = null; } };
    try { inner.rename(); } catch(e) { if (e.name === 'TypeError') return 0; }
    return 10;
}
