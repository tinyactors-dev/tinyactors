// Number's object path enters the built-in conversion body through a scheduler
// bridge. Both its tail conversion branch and its non-tail branches must be
// classified from the actual graph, without nesting an engine settle per order.
function convertedOrder(count) {
    return Number({ valueOf() { return count ? convertedOrder(count - 1) + 1 : 0; } });
}

function accessorOrder(count) {
    return Number({
        get valueOf() {
            return () => count ? accessorOrder(count - 1) + 1 : 0;
        }
    });
}

function fallbackOrder(count) {
    return Number({
        valueOf() { return {}; },
        toString() { return count ? fallbackOrder(count - 1) + 1 : 0; }
    });
}

function exoticOrder(count) {
    return Number({
        [Symbol.toPrimitive](hint) {
            if (hint !== "number") throw "wrong conversion hint";
            return count ? exoticOrder(count - 1) + 1 : 0;
        }
    });
}

function rejectedOrder(count) {
    return Number({
        valueOf() {
            if (!count) throw 41;
            return rejectedOrder(count - 1) + 1;
        }
    });
}

export function main() {
    const results = [convertedOrder(1200), accessorOrder(1200), fallbackOrder(1200), exoticOrder(1200)];
    try { rejectedOrder(1200); } catch (error) { results.push(error); }
    // The unary-call binding can be replaced by guest code. Do not use the
    // original native's classification for a patched callback or skip its work.
    const original = globalThis.Number;
    try {
        globalThis.Number = value => +value + 7;
        results.push(convertedOrder(1200));
    } finally {
        globalThis.Number = original;
    }
    results.push(Number(37), Number(12n));
    return results;
}
