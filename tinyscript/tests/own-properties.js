function override() { return "custom"; }

export function main() {
    const own = Object.hasOwn, inherited = Object.prototype.hasOwnProperty;
    if (own.name !== 'hasOwn' || own.length !== 2 || inherited.length !== 1) return 1;
    const record = Object.create({a: true});
    record.b = undefined;
    if (own(record, 'a') || !own(record, 'b') || !record.hasOwnProperty('b')) return 2;
    if (!own(Object.prototype, 'hasOwnProperty') || Object.prototype.propertyIsEnumerable('hasOwnProperty')) return 3;
    if (!own(globalThis, 'undefined') || globalThis.propertyIsEnumerable('undefined')) return 4;
    const key = Symbol('x'), array = [];
    array.length = 10000000;
    array[9999999] = undefined;
    array[key] = 0;
    if (own(array, 0) || !own(array, '9999999') || !array.hasOwnProperty('length') ||
        !Reflect.apply(inherited, array, [key])) return 5;
    if (!own('🪲', 'length') || !'🪲'.hasOwnProperty(1) || own('🪲', 2) || own('🪲', '01')) return 6;
    if (!own(own, 'length') || !own(override, 'name') || own(Object.is, 'prototype')) return 7;
    const result = [1].values().next();
    if (!own(result, 'done') || !result.hasOwnProperty('value') || own(new Set(), 'size')) return 8;
    if (own(42, 'toString') || own(true, 'valueOf') || own(1n, key)) return 9;
    if (array.hasOwnProperty !== inherited || Reflect.apply(own, null, [array, 'missing'])) return 10;
    if (own({}, {}) || !own({'0': undefined}, -0)) return 11;
    try { own(null, 'a'); return 12; } catch (e) { if (e.name !== 'TypeError') return 13; }
    try { Reflect.apply(inherited, undefined, ['b']); return 14; } catch(e) { if (e.name !== 'TypeError') return 15; }
    Object.prototype.hasOwnProperty = override;
    const replaced = [].hasOwnProperty('length');
    Object.prototype.hasOwnProperty = inherited;
    return replaced === 'custom' && [].hasOwnProperty('length') ? 0 : 16;
}
