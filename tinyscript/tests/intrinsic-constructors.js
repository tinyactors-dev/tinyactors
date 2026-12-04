function alternate(n) { return 'new' + n; }
function AlternatePrototype() {}
function replaceNumber(n) { globalThis.Number = alternate; return n; }
function replaceStatic(n) { String.fromCharCode = alternate; return n; }
function numberLoop(n) {
    let count = 0;
    for (let i=0; i<n; i++) count = count + Number(i);
    return count;
}
export function main() {
    const O = Object, N = Number, I = BigInt, S = String;
    if (N !== globalThis.Number || S !== globalThis.String || O !== globalThis.Object || I !== globalThis.BigInt) return 1;
    if (N.name !== 'Number' || S.name !== 'String' || O.length !== 1 || I.length !== 1 || N.length !== 1) return 2;
    if (S() !== '' || I('42') !== 42n || !N.isNaN(N(undefined)) || N() !== 0 || S(Symbol('s')) !== 'Symbol(s)') return 3;
    if (O(3).valueOf() !== 3 || O(null).constructor !== O || typeof O() !== 'object') return 4;
    if (O.prototype.constructor !== O || N.prototype.constructor !== N || I.prototype.constructor !== I ||
        S.prototype.constructor !== S || 'hello'.constructor !== S || 1n.constructor !== I) return 5;
    if (N.EPSILON !== 2**-52 || N.parseInt !== parseInt || N.parseFloat !== parseFloat || N.MAX_SAFE_INTEGER !== 9007199254740991) return 6;
    if (O.getPrototypeOf(Object(42)) !== N.prototype || O.getPrototypeOf(O.create(null)) !== null) return 7;
    const methods = [O.getOwnPropertyNames,O.getOwnPropertySymbols,O.keys,O.values,O.entries];
    for (const fn of methods) if(fn.length !== 1 || typeof fn !== 'function') return 8;
    if (String(O.keys({x:1,y:2})) !== 'x,y' || I.asIntN(8, 255n) !== -1n || I.asUintN(8,-1n) !== 255n) return 9;
    if (S.fromCodePoint(0x1fab2) !== '🪲' || S.fromCharCode(65) !== 'A') return 10;
    if (O.keys(N).length || O.keys(I).length || O.keys(S).length || O.keys(O).length) return 11;
    try { N.MAX_VALUE = 0; return 12; } catch(e) { if(e.name !== 'TypeError') return 13; }
    try { S.prototype = {}; return 14; } catch(e) { if(e.name !== 'TypeError') return 15; }
    if (new N('9').valueOf() !== 9 || new S('abc')[2] !== 'c' || new S().valueOf() !== '') return 18;
    const custom = Reflect.construct(S,['abc'],AlternatePrototype);
    if (O.getPrototypeOf(custom) !== AlternatePrototype.prototype || custom[0] !== 'a' || Reflect.apply(S.prototype.valueOf, custom, []) !== 'abc') return 19;
    const num = Reflect.construct(N,['4'],AlternatePrototype);
    if (O.getPrototypeOf(num) !== AlternatePrototype.prototype || Reflect.apply(N.prototype.valueOf, num, []) !== 4) return 20;
    const obj = {a:1};
    if (Reflect.construct(O,[obj],O) !== obj || Reflect.construct(O,[obj],AlternatePrototype) === obj) return 21;
    try { Reflect.construct(I,[3]); return 22; } catch(e) { if(e.name !== 'TypeError') return 23; }
    try { new I(3); return 24; } catch(e) { if(e.name !== 'TypeError') return 25; }
    if (numberLoop(3) !== 3 || Number(replaceNumber('4')) !== 4 || Number(4) !== 'new4') return 26;
    if (numberLoop(3) !== '0new0new1new2') return 27;
    if (String.fromCharCode(replaceStatic(65)) !== 'A' || String.fromCharCode(65) !== 'new65') return 28;
    const originalFinite = N.isFinite;
    if (!Reflect.deleteProperty(N,'isFinite') || N.isFinite !== undefined || !originalFinite(1)) return 30;
    class DerivedNumber extends N {}
    const derived = new DerivedNumber(12);
    if (O.getPrototypeOf(derived) !== DerivedNumber.prototype || derived.valueOf() !== 12) return 31;
    const bound = S.bind(undefined,'bound');
    const bounded = new bound();
    if (O.getPrototypeOf(bounded) !== S.prototype || bounded.valueOf() !== 'bound') return 32;
    globalThis.Number = 17;
    if (typeof Number !== 'number') return 29;
    S.fromCharCode = alternate;
    if (globalThis.String.fromCharCode(2) !== 'new2') return 16;
    globalThis.Number = alternate;
    if (globalThis.Number(2) !== 'new2' || Number !== alternate || typeof N(2) !== 'number' || N.prototype.constructor !== N) return 17;
    return 0;
}
