// Logical assignment (ECMA-262 13.15.2): the target is read once, and the
// right-hand side is evaluated and written only when the value read is
// nullish (??=), falsy (||=) or truthy (&&=).
export function main() {
    let missing = null, zero = 0, one = 1, empty = '';
    missing ??= 3;
    zero ||= 7;
    one &&= 9;
    empty ||= 'filled';
    if (missing !== 3 || zero !== 7 || one !== 9 || empty !== 'filled') return 1;

    let evaluated = 0;
    function count() { ++evaluated; return 4; }
    let kept = 5, falsy = 0;
    kept ??= count();
    kept ||= count();
    falsy &&= count();
    if (kept !== 5 || falsy !== 0 || evaluated !== 0) return 2;

    // A read-only binding throws only when the assignment takes place.
    const fixed = 1;
    fixed ||= 2;
    fixed ??= 2;
    try {
        fixed &&= 2;
        return 3;
    } catch (error) {
        if (!(error instanceof TypeError)) return 4;
    }

    const order = { total: undefined, items: 2, discount: 0 };
    const total = (order.total ??= 40);
    const items = (order.items ??= 8);
    const discount = (order.discount ||= 5);
    const halved = (order.items &&= 1);
    if (total !== 40 || items !== 2 || discount !== 5 || halved !== 1) return 5;
    if (order.total !== 40 || order.items !== 1 || order.discount !== 5) return 6;

    const lines = [null, 2];
    lines[0] ??= 10;
    lines[1] &&= 20;
    if (lines[0] !== 10 || lines[1] !== 20) return 7;
    const field = 'status';
    const payment = {};
    payment[field] ??= 'pending';
    payment[field] ??= 'settled';
    if (payment.status !== 'pending') return 8;

    // The getter runs once; the setter only when the assignment takes place.
    let reads = 0, writes = 0;
    const session = { get token() { ++reads; return 'abc'; }, set token(value) { ++writes; } };
    session.token ||= 'new';
    session.token ??= 'new';
    if (reads !== 2 || writes !== 0) return 9;
    session.token &&= 'rotated';
    if (reads !== 3 || writes !== 1) return 10;
    return 0;
}
