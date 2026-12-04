export function main() {
    const units = String.fromCharCode;
    const points = String.fromCodePoint;
    const concat = String.prototype.concat;
    if (units.name !== 'fromCharCode' || points.name !== 'fromCodePoint' || concat.name !== 'concat') return 1;
    if (units.length !== 1 || points.length !== 1 || concat.length !== 1) return 2;
    if (units() !== '' || points() !== '' || 'abc'.concat() !== 'abc') return 3;
    if (String.fromCharCode(-1.6, 65537, NaN, Infinity) !== '\uffff\x01\0\0') return 4;
    if (points(0x10ffff, '65', [66], 0xd800) !== '\udbff\udfffAB\ud800') return 5;
    if (Reflect.apply(units, {}, [0xd83e,0xdeb2]) !== '🪲' || points(0x1fab2) !== '🪲') return 6;
    if ('x'.concat(undefined, null, [1,2], '\udfff', 3n) !== 'xundefinednull1,2\udfff3') return 7;
    if (Reflect.apply(concat, 42, [true,'',0]) !== '42true0') return 8;
    try { Reflect.apply(concat, null, []); return 9; } catch (e) { if (e.name !== 'TypeError') return 10; }
    try { ''.concat(Symbol('x')); return 11; } catch (e) { if(e.name !== 'TypeError') return 12; }
    try { points(0x110000, 1n); return 13; } catch (e) { if (e.name !== 'RangeError') return 14; }
    try { points(1n, 0x110000); return 15; } catch (e) { if (e.name !== 'TypeError') return 16; }
    try { points(0.5); return 17; } catch (e) { if (e.name !== 'RangeError') return 18; }
    return 0;
}
