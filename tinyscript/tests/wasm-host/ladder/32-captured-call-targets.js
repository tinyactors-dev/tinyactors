// A call's earlier target is not a promise about a captured cell's later value.
// Keep the independent numeric expectations: backend agreement alone can hide a stale target.
function expect(actual, expected, message) {
    if (actual !== expected) throw new Error(message);
    return actual;
}

function accrued(remaining) {
    return remaining ? 1 + accrued(remaining - 1) : 0;
}

function patternQuotes() {
    function quote() { return 9; }
    function replacement() { return 56; }
    const original = quote;
    let fee = 1;
    function read() { return quote(); }
    const before = read();
    [quote = replacement] = [];
    expect(read(), 56, 'array default replaces captured function declaration');
    ({ rate: quote = original } = {});
    expect(read(), 9, 'object default restores captured function declaration');
    function change() {
        [quote = replacement, fee = 17] = [];
        expect(read(), 56, 'array default writes outer function cell');
        expect(fee, 17, 'array default writes outer mutable lexical cell');
        ({ rate: quote = original, fee = 19 } = {});
        expect(read(), 9, 'object default writes outer function cell');
    }
    change();
    expect(fee, 19, 'default patterns write outer mutable lexical cell');
    function replace() { ({ rate: quote = replacement } = {}); }
    replace();
    expect(original(), 9, 'pattern assignment preserves copied function identity');
    return before * 10000 + read() * 100 + quote();
}

function replacedQuote() {
    expect(patternQuotes(), 95656, 'default pattern assignments share current function cell');
    let quote = quantity => quantity + 3;
    const original = quote;
    function invoice(quantity) { return quote(quantity) + 10; }
    function replace() {
        function install() { quote = quantity => accrued(quantity) + 40; }
        install();
    }
    const before = expect(invoice(2), 15, 'initial captured quote');
    replace();
    const after = expect(invoice(3500), 3550, 'nested replacement reaches recursive quote');
    const retained = expect(original(2), 5, 'copied function keeps original identity');
    let shadowed;
    {
        // Same spelling, different cell: neither this assignment nor this call replaces
        // invoice's quote. A name-only target set must not confuse the two bindings.
        let quote = quantity => quantity + 700;
        quote = quantity => quantity + 900;
        shadowed = expect(quote(2), 902, 'block-local quote');
        expect(invoice(2), 52, 'block shadow does not replace captured quote');
    }
    return [before, after, retained, shadowed, expect(invoice(3), 53, 'outer quote survives shadow')];
}

function subscription(rate) {
    let calls = 0;
    let quote = quantity => { ++calls; return rate * quantity + calls; };
    const original = quote;
    return {
        invoice(quantity) { return quote(quantity) + 1; },
        original(quantity) { return original(quantity); },
        replace() {
            quote = quantity => { ++calls; return accrued(quantity) + rate + calls; };
        }
    };
}

function distinctSubscriptions() {
    // Both instances use the same function bodies but have different rate/calls cells.
    const small = subscription(2), large = subscription(7);
    const first = expect(small.invoice(3), 8, 'small subscription capture');
    const second = expect(large.invoice(3), 23, 'large subscription capture');
    small.replace();
    const changed = expect(small.invoice(3500), 3505, 'only small subscription replaced');
    const unchanged = expect(large.invoice(3), 24, 'large subscription not replaced');
    const retained = expect(small.original(3), 9, 'old identity shares live calls cell');
    const resumed = expect(small.invoice(2), 9, 'new identity shares same calls cell');
    return [first, second, changed, unchanged, retained, resumed];
}

function wrappedAssignment() {
    let quote = () => 9;
    function invoice() { return quote(); }
    expect(invoice(), 9, 'initial quote');
    ((quote)) = () => 56;
    expect(invoice(), 56, 'parentheses preserve the captured assignment target');
    expect(quote(), 56, 'direct read sees the same replacement');
}

export function main() {
    wrappedAssignment();
    return [replacedQuote(), distinctSubscriptions()];
}
