// Numeric recursion needs positive engine fuel even when no GC reference is live.
function subtotal(depth: number): number {
    return depth === 0 ? 0 : subtotal(depth - 1) + 1;
}

// Numeric locals retained across a recursive call count towards the engine budget,
// but must not become padding in the GC root frame.
function wideSubtotal(depth: number): number {
    const a = depth + 1, b = depth + 2, c = depth + 3, d = depth + 4;
    const e = depth + 5, f = depth + 6, g = depth + 7, h = depth + 8;
    const i = depth + 9, j = depth + 10, k = depth + 11, l = depth + 12;
    const m = depth + 13, n = depth + 14, o = depth + 15, p = depth + 16;
    const previous = depth ? wideSubtotal(depth - 1) : 0;
    return previous + a + b + c + d + e + f + g + h + i + j + k + l + m + n + o + p;
}

function callbackSubtotal(depth: number): number {
    return depth ? [depth].map(() => callbackSubtotal(depth - 1))[0] + 1 : 0;
}

function declined(depth: number): number {
    if (depth === 0) throw 41;
    return declined(depth - 1) + 1;
}

export function main() {
    let rejected = 0;
    try { declined(1500); } catch (error) { rejected = Number(error); }
    const totals = [subtotal(1500), wideSubtotal(1000), callbackSubtotal(1000), rejected,
        subtotal(2), wideSubtotal(2)];
    if (JSON.stringify(totals) !== '[1500,8144136,1000,41,2,456]')
        throw new Error('bounded entry changed invoice totals after unwind');
    return totals;
}
