function changeCount(args) {
    args[0] = 3;
    return 'xy';
}

export function main() {
    if ('xy'.repeat(2.9) !== 'xyxy' || 'z'.repeat(-0.9) !== '' || 'z'.repeat() !== '') return 1;
    if (''.repeat(1e40) !== '' || 'z'.repeat(' 3 ') !== 'zzz' || 'z'.repeat(NaN) !== '') return 2;
    if ('X'.padStart(6, 'xy') !== 'xyxyxX' || 'X'.padEnd(6, 'xy') !== 'Xxyxyx') return 3;
    if ('x'.padStart(3) !== '  x' || ''.padEnd(2, undefined) !== '  ') return 4;
    if ('🪲'.padStart(3, '🪲') !== '\ud83e🪲' || 'a'.padEnd(2,'🪲') !== 'a\ud83e') return 5;
    if ('z'.padEnd(Infinity, '') !== 'z' || 'z'.padEnd(1.9, Symbol()) !== 'z') return 6;
    if ('x'.padStart(3, 0) !== '00x' || 'x'.padStart('3', null) !== 'nux') return 7;
    const count = [1];
    if ('z'.padEnd(count, changeCount(count)) !== 'zxy') return 8;
    const pad = 'z'.padStart;
    if (pad !== ''.padStart || pad.name !== 'padStart' || pad.length !== 1) return 9;
    if (Reflect.apply(pad, 12, [5, 'x']) !== 'xxx12') return 10;
    if (Reflect.apply(''.repeat, true, [2]) !== 'truetrue') return 11;
    try { ''.repeat(-1); return 12; } catch (e) { if (e.name !== 'RangeError') return 13; }
    try { ''.repeat(Infinity); return 14; } catch (e) { if (e.name !== 'RangeError') return 15; }
    try { 'x'.padStart(Infinity, 'x'); return 16; } catch (e) { if (e.name !== 'RangeError') return 17; }
    try { 'x'.padStart(2, Symbol()); return 18; } catch (e) { if (e.name !== 'TypeError') return 19; }
    try { 'x'.repeat(2n); return 20; } catch (e) { if (e.name !== 'TypeError') return 21; }
    try { 'x'.padEnd(Symbol(), ''); return 22; } catch (e) { if (e.name !== 'TypeError') return 23; }
    try { Reflect.apply(pad, null, [0]); return 24; } catch (e) { if (e.name !== 'TypeError') return 25; }
    return 0;
}
