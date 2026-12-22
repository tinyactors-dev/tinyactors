// Generated rules can invoke a callable from the enclosing program. The callback reads that
// program's current binding and calls another generated rule, crossing both ways in one call.
let fee = 3;

export function main() {
    const discount = new Function('cents', 'return cents - 2;');
    const quote = new Function('adjust, cents', 'return adjust(cents);');
    const adjust = (cents) => discount(cents) + fee;
    fee = 7;
    return quote(adjust, 37);
}
