// Direct eval keeps the caller's cells through trivia, parentheses and identifier escapes.
// Indirect calls must still compile in the global environment, not capture the caller's names.
function commented() {
    let total = 9;
    function receipt() { return total; }
    function read() { return receipt(); }
    const before = read();
    eval /* checkout adjustment */ ('receipt = () => 56; total = 10');
    return [before, read(), receipt(), total];
}

function escaped() {
    let total = 9;
    function receipt() { return total; }
    function read() { return receipt(); }
    function adjust() {
        ( /* opening */ (\u0065val /* name */) /* closing */ )
            /* arguments */ ('receipt = () => 56; total = 10');
    }
    const before = read();
    adjust();
    return [before, read(), receipt(), total];
}

function lifted() {
    function receipt() { return 9; }
    const before = receipt();
    ( /* opening */ eval /* name */ ) /* arguments */ ('receipt = () => 56');
    return [before, receipt()];
}

function indirect() {
    let checkoutEvalLocal = 9;
    const alias = eval;
    return [
        (0, eval)('typeof checkoutEvalLocal'),
        eval?.('typeof checkoutEvalLocal'),
        (\u0065val) /* optional */ ?.('typeof checkoutEvalLocal'),
        alias('typeof checkoutEvalLocal'),
        eval.call(null, 'typeof checkoutEvalLocal'),
        checkoutEvalLocal
    ];
}

function unrelated() {
    let total = 7;
    function receipt() { return total; }
    function read() { return receipt(); }
    return read();
}

export function main() {
    const results = [commented(), escaped(), lifted(), indirect(), unrelated()];
    const expected = '[[9,56,56,10],[9,56,56,10],[9,56],["undefined","undefined","undefined","undefined","undefined",9],7]';
    if (JSON.stringify(results) !== expected) throw new Error('eval call target');
    return results;
}
