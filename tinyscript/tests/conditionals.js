function seen(value) {
    console.log(value);
    return value;
}

function discard(value) {
    console.log(value);
}

function shadow(Infinity, NaN, undefined) {
    return Infinity ? NaN : undefined;
}

export function main() {
    console.log(NaN ? seen(91) : -1 ? seen(2) : seen(92));
    console.log(0 && seen(1) || seen(2) && (0 || seen(3)));
    console.log(1 / (-0 && seen(4)));
    console.log((NaN || Infinity) && -6);
    console.log(0n || 42n && -1n);
    console.log(+!(void seen(5) !== undefined));
    console.log((undefined ? -9 : 8) * 2);
    console.log(0n ? 5n : -3n ? 41n : 8n);
    console.log(Math.max(2, 0 ? 50 : 5, 6));
    let count = 2;
    while (count) { count--; }
    for (let n = 2; n; n--) { count++; }
    console.log(count);
    if (void seen(6)) { console.log(99); }
    true ? discard(7) : discard(99);
    console.log(shadow(0, 3, 13));
    const empty = null;
    console.log(empty ?? seen(8));
    console.log(discard(9) ?? seen(10));
    console.log(0 ?? seen(99));
    console.log(+(false ?? seen(99)));
    console.log(NaN ?? seen(99));
    console.log(0n ?? seen(99));
    console.log(+(null === null) + +(null !== undefined) + +(!empty));
    console.log(Math.max(empty, -2));
    console.log(1 + ((empty ?? 0) || 4));
    console.log(1 / (-0 ?? 1));
}
