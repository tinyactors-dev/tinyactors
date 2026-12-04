function counter(start) {
    let count = start;
    const read = () => count;
    const advance = (n) => { count += n; return count; };
    return {read, advance};
}

function byReceiver() {
    return {lexical: () => this, ordinary: function () { return this; }};
}

function nested(start) { return () => step => { start += step; return start; }; }

function hoisted(n) {
    return even(n);
    function even(x) { return x === 0 || odd(x - 1); }
    function odd(x) { return x !== 0 && even(x - 1); }
}

function track(base) {
    let high = base;
    let low = base;
    return (a, b) => { if (a > high) high = a; if (b < low) low = b; return high - low; };
}

function genericUse(start) {
    const f = track(start);
    const first = f(12, 3);
    return first + Number(f("20", -1));
}

function numericUse(start) {
    const f = track(start);
    const g = track(5);
    const first = f(8, 2);
    return first + f(9, 6) + g(6, 4);
}

export function main() {
    const a = counter(10);
    const b = counter(20);
    if (a.advance(3) !== 13 || a.read() !== 13 || b.read() !== 20) return 1;
    const keys = new Map();
    keys.set(a.read, 1);
    keys.set(b.read, 2);
    if (keys.size !== 2 || keys.get(a.read) !== 1 || a.read === b.read) return 2;
    const parent = {make: byReceiver};
    const children = parent.make();
    if (children.lexical() !== parent || children.ordinary() !== children) return 3;
    const unbound = byReceiver();
    if (unbound.lexical() !== undefined) return 4;
    const bump = nested(7)();
    if (bump(2) !== 9 || bump(3) !== 12 || !hoisted(6) || hoisted(5)) return 5;
    const fromLoop = [];
    for (let i = 0; i < 4; i++) {
        if (i === 1) continue;
        fromLoop.push(() => i);
    }
    if (fromLoop[0]() !== 0 || fromLoop[1]() !== 2 || fromLoop[2]() !== 3) return 6;
    const pairs = [];
    for (let value of [2n, "7", 9]) {
        pairs.push({next: () => { value++; return value; }, read: () => value});
    }
    if (pairs[0].next() !== 3n || pairs[0].read() !== 3n || pairs[1].next() !== 8 || pairs[2].read() !== 9) return 7;
    const self = function recur(n) { return n === 0 ? recur : recur(n - 1); };
    if (self(3) !== self) return 8;
    const inner = x => { const outer = () => x; { let x = 14; if (outer() === x) return 0; } return outer(); };
    if (inner(42) !== 42) return 9;
    if (numericUse(4) !== 15 || genericUse(3) !== 30) return 10;
    return 0;
}
