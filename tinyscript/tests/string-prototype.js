function replacement(index) { return this + '|' + index; }
function replaceWhileEvaluating() { String.prototype.charAt = replacement; return 0; }

export function main() {
    const original = 'xy'.charAt;
    const proto = String.prototype;
    if (proto !== String.prototype || 'ab'.__proto__ !== proto || Object.getPrototypeOf('abc') !== proto) return 1;
    if (Object.getPrototypeOf(proto) !== Object.prototype || !Object.hasOwn(proto, 'length') || proto.length !== 0) return 2;
    if (proto.propertyIsEnumerable('length') || !Object.hasOwn(proto, 'repeat') || proto.propertyIsEnumerable('repeat')) return 3;
    if (Object.keys(proto).length !== 0 || proto.toString() !== '' || String(proto) !== '' || proto.valueOf() !== '') return 4;
    if (proto.toString === proto.valueOf || proto.toString.name !== "toString" || proto.valueOf.length !== 0) return 5;
    if (Reflect.apply(Object.prototype.toString, proto, []) !== '[object String]') return 6;
    if (Reflect.apply(proto.valueOf, '🪲', []) !== '🪲' || Reflect.apply(proto.toString, 'abc', []) !== 'abc') return 7;
    try { Reflect.apply(proto.valueOf, Object.create(proto), []); return 8; } catch(e) { if(e.name !== 'TypeError') return 9; }
    try { proto.length = 5; return 10; } catch (e) { if (e.name !== 'TypeError') return 11; }
    const child = Object.create(proto);
    try { child.length = 1; return 12; } catch(e) { if(e.name !== 'TypeError') return 13; }
    if ('xy'.charAt(replaceWhileEvaluating()) !== 'x') return 14;
    if ('xy'.charAt(1) !== 'xy|1' || 'z'['charAt'] !== replacement) return 15;
    if (Reflect.apply(original, 'xy', [1]) !== 'y') return 16;
    proto.charAt = original;
    if ('xy'.charAt(1) !== 'y' || 'xy'.charCodeAt(1) !== 121) return 17;
    const key = Symbol('test');
    proto[key] = 9;
    if ('x'[key] !== 9 || !proto.propertyIsEnumerable(key) || Object.hasOwn('x', key)) return 18;
    const replacementRoot = {inherited: 54};
    Object.setPrototypeOf(proto, replacementRoot);
    if ('x'.inherited !== 54 || proto.__proto__ !== replacementRoot || 'x'.__proto__ !== proto) return 19;
    Object.setPrototypeOf(proto, Object.prototype);
    if (proto.hasOwnProperty('inherited') || 'x'.inherited !== undefined) return 20;
    return 0;
}
