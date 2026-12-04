function marker(target) { target.called = true; return 42; }

export function main() {
    const target = {called: false};
    if ((0 ?? absent) !== 0 || typeof (absent) !== "undefined") return 1;
    try { return absent.child; }
    catch (e) { if (Object.getPrototypeOf(e) !== ReferenceError.prototype || e.message !== "absent is not defined") return 2; }
    try { absent = marker(target); return 3; }
    catch (e) { if (!target.called || e.name !== "ReferenceError") return 4; }
    target.called = false;
    try { absent(marker(target)); return 5; }
    catch (e) { if (target.called || e.name !== "ReferenceError") return 6; }
    let outer = 1;
    try { const a = typeof outer; let outer = 2; return 7; }
    catch (e) { if (outer !== 1 || e.name !== "ReferenceError") return 8; }
    try { const a = value; let value = 2; return 9; }
    catch (e) { if (e.name !== "ReferenceError") return 10; }
    try { const local = local; return 11; }
    catch (e) { if (e.name !== "ReferenceError") return 12; }
    if (typeof outside !== "undefined") return 13;
    if (false) { let outside = 2; }
    return 0;
}
