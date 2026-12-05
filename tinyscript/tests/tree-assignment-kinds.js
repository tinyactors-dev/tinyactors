// A variable assigned values of other kinds than its first: an object, an array or a function after
// undefined, a number, a string or another kind, each kept as a tagged value. Each in a function the
// tree lowering takes.
export function main() {
    var cart;
    cart = { items: 1 };
    if (cart.items !== 1) return 1;
    var lines = [];
    lines = ["A-12"];
    if (lines[0] !== "A-12") return 2;
    var total;
    total = function () { return 42; };
    if (total() !== 42) return 3;
    let state = 1;
    state = { paid: true };
    if (state.paid !== true) return 4;
    let note = "none";
    note = [2];
    note = null;
    if (note !== null) return 5;
    let refund = {};
    const last = (refund = [3]);
    if (last[0] !== 3 || refund !== last) return 6;
    return 0;
}
