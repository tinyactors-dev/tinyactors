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
    // An object argument is converted by its own methods, in argument order.
    const seen = [];
    const unit = (n) => ({ valueOf() { seen.push(n); return 64 + n; }, toString() { seen.push(-n); return 'T' + n; } });
    if (units(unit(1), 66, unit(3)) !== 'ABC' || points(unit(2)) !== 'B' || seen.join() !== '1,3,2') return 19;
    if (String(unit(4)) !== 'T4' || 'x'.concat(unit(5), 1) !== 'xT51' || String(Symbol('s')) !== 'Symbol(s)') return 20;
    try { points({ valueOf() { return 1.5; } }, { valueOf() { seen.push('late'); return 1; } }); return 21; }
    catch (e) { if (e.name !== 'RangeError' || seen.includes('late')) return 22; }
    try { String({ toString: 0, valueOf: 0 }); return 23; } catch (e) { if (e.name !== 'TypeError') return 24; }
    if (String.raw({ raw: { length: 3, 0: 'a', 1: 'b', 2: 'c' } }, unit(6), 7) !== 'aT6b7c') return 25;
    try { String.raw({ raw: { get length() { throw new RangeError('length'); } } }); return 26; }
    catch (e) { if (e.name !== 'RangeError') return 27; }
    return 0;
}
