function alternate(n) { return 'new' + n; }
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
    S.fromCharCode = alternate;
    if (globalThis.String.fromCharCode(2) !== 'new2') return 16;
    globalThis.Number = alternate;
    if (globalThis.Number(2) !== 'new2' || Number !== alternate || typeof N(2) !== 'number' || N.prototype.constructor !== N) return 17;
    return 0;
}
