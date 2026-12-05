// A write to a name nothing declares, in a module with no scripts: the global object's property when
// it has one, else a ReferenceError after the value is computed, in a plain assignment and in a
// pattern; a non-writable property is a TypeError. Returns 0 when every check holds.
function plain() {
    let steps = 0;
    try { undeclaredTotal = (steps++, 1); return 1; } catch (error) { if (!(error instanceof ReferenceError) || steps !== 1) return 2; }
    try { lateTotal = (globalThis.lateTotal = 1, 2); return 3; } catch (error) { if (!(error instanceof ReferenceError)) return 4; }
    globalThis.orderCount = 0;
    orderCount = 2;
    orderCount += 3;
    if (globalThis.orderCount !== 5) return 5;
    Object.defineProperty(globalThis, "frozenRate", { value: 1, writable: false });
    try { frozenRate = 2; return 6; } catch (error) { if (!(error instanceof TypeError)) return 7; }
    return 0;
}
function patterns() {
    try { [undeclaredItem] = [1]; return 11; } catch (error) { if (!(error instanceof ReferenceError)) return 12; }
    try { ({ sku: undeclaredSku = "a" } = {}); return 13; } catch (error) { if (!(error instanceof ReferenceError)) return 14; }
    globalThis.cartSize = 0;
    [cartSize] = [4];
    if (cartSize !== 4) return 15;
    ({ size: cartSize } = { size: 6 });
    if (globalThis.cartSize !== 6) return 16;
    for ([cartSize] of [[7], [8]]) {}
    if (cartSize !== 8) return 17;
    return 0;
}
export function main() {
    return plain() || patterns();
}
