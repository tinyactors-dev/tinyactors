let effects = 0;

function mark() { effects++; return 2; }
function fail() { throw new RangeError('read'); }

export function main() {
    const n = 1, big = 4n;
    try { n = mark(); return 1; }
    catch (e) { if (e.name !== 'TypeError' || effects !== 1 || n !== 1) return 2; }
    try { n += fail(); return 3; }
    catch (e) { if (e.name !== 'RangeError' || n !== 1) return 4; }
    const change = () => { big -= 2n; };
    try { change(); return 5; }
    catch (e) { if (e.name !== 'TypeError' || big !== 4n) return 6; }
    try { return n++; }
    catch (e) { if (e.name !== 'TypeError') return 7; }
    try { return ++big; }
    catch (e) { if (e.name !== 'TypeError') return 8; }
    try { late = mark(); const late = 9; return 9; }
    catch (e) { if (e.name !== 'ReferenceError' || effects !== 2) return 10; }
    try { late += mark(); const late = 9; return 11; }
    catch (e) { if (e.name !== 'ReferenceError' || effects !== 2) return 12; }
    try { const act = () => { late = fail(); }; act(); const late = 9; return 13; }
    catch (e) { if (e.name !== 'RangeError') return 14; }
    try { const act = () => ++late; act(); const late = 9; return 15; }
    catch (e) { if (e.name !== 'ReferenceError') return 16; }
    return 0;
}
