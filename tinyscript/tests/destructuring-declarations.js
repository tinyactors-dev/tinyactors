// Binding patterns in let, const and var declarations (ECMA-262 14.3.3):
// objects through property reads, arrays through the iterator protocol,
// with nesting, defaults, holes and rest elements.
const checkout = { cart: 'c-17', items: [{ sku: 'tea', quantity: 2 }, { sku: 'mug', quantity: 1 }] };
const { cart, items: [firstItem, ...otherItems] } = checkout;
var [shipping = 'standard', coupon] = [];
let { currency = cart.length > 0 ? 'EUR' : 'USD' } = {};

export function main() {
    if (cart !== 'c-17' || firstItem.sku !== 'tea' || otherItems.length !== 1) return 1;
    if (shipping !== 'standard' || coupon !== undefined || currency !== 'EUR') return 2;

    const order = { id: 7, total: 40, lines: [{ sku: 'a', quantity: 2 }, { sku: 'b', quantity: 1 }] };
    const { id, total: amount, status = 'open' } = order;
    if (id !== 7 || amount !== 40 || status !== 'open') return 3;
    let [first, , third = 'none'] = order.lines;
    if (first.sku !== 'a' || third !== 'none') return 4;
    const { lines: [{ sku }, { quantity }] } = order;
    if (sku !== 'a' || quantity !== 1) return 5;
    const [, , ...late] = [1, 2, 3, 4];
    if (late.length !== 2 || late[0] !== 3) return 6;
    const { id: ignored, ...summary } = order;
    if (ignored !== 7 || summary.id !== undefined || summary.total !== 40) return 7;
    const field = 'total';
    const { [field]: computed } = order;
    if (computed !== 40) return 8;
    try {
        const { missing } = null;
        return 9;
    } catch (error) {
        if (!(error instanceof TypeError)) return 10;
    }

    // An array pattern takes only the values it needs, then closes the iterator.
    let pulled = 0, closed = 0;
    const payments = {
        [Symbol.iterator]() {
            return { next() { return { value: ++pulled, done: false }; }, return() { ++closed; return {}; } };
        },
    };
    const [one, two] = payments;
    if (one !== 1 || two !== 2 || pulled !== 2 || closed !== 1) return 11;

    // A default runs only for undefined, and a function there takes the name.
    let evaluated = 0;
    const { retries = ++evaluated, timeout = ++evaluated, handler = function () {} } = { retries: 0 };
    if (retries !== 0 || timeout !== 1 || evaluated !== 1 || handler.name !== 'handler') return 12;

    // Each iteration binds its own names, and closures see them.
    const readers = [];
    for (let i = 0; i < 2; i++) {
        const [value] = [i * 10];
        readers.push(() => value);
    }
    if (readers[0]() !== 0 || readers[1]() !== 10) return 13;
    return 0;
}
