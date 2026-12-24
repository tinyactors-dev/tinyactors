// Synthetic adapters must not replace the real callee's frame, receiver or completion protocol.
export function guest() {
    return function (...items) {
        const id = typeof this === 'object' ? this.id : this;
        return id + items.length + items[0];
    };
}

export function native() { return Math.abs; }
export function bound() { return guest().bind(50, 3); }
export function proxy() {
    return new Proxy(guest(), { apply(target, receiver, items) { return items[0] + 100; } });
}
export function hooked() { return String.prototype.search; }
export function rejected() { return function () { throw { invoice: 41 }; }; }

// Keep every compact arity below the full dispatch width.
export function wide(next) { return next(1, 2, 3, 4); }

function invokeZero(next) { return 1 + next(); }
function invokeOne(next, item) { return 1 + next(item); }
function invokeTwo(next, left, right) { return 1 + next(left, right); }
function invokeThree(next, a, b, c) { return 1 + next(a, b, c); }
function recurse(next, remaining) { return remaining ? 1 + next(next, remaining - 1) : 0; }
function forward(next, remaining) { return remaining ? next(next, remaining - 1) : 0; }

export function main() {
    const invoice = { id: 40, submit: guest() };
    const retained = { id: 41, lines: [1, 2, 3] };
    const number = Number;
    const converted = invokeOne(number, { valueOf() { return retained.id; } });
    const zero = invokeZero(() => 2);
    const one = invokeOne(native(), -2);
    const two = invokeTwo((left, right) => left + right, 2, 3);
    const three = invokeThree((a, b, c) => a + b + c, 2, 3, 4);
    if (zero !== 3 || one !== 3 || two !== 6 || three !== 10 || converted !== 42 ||
        invoice.submit(2) !== 43 || bound()(2) !== 55 || proxy()(2) !== 102 ||
        invokeOne(bound(), 2) !== 56 || invokeOne(proxy(), 2) !== 103 ||
        'unpaid'.search(/paid/) !== 2 || invokeOne(hooked().bind('unpaid'), /paid/) !== 3 ||
        recurse(recurse, 64) !== 64 || forward(forward, 64) !== 0)
        throw new Error('synthetic dispatch changed an invoice');
    try { invokeZero(rejected()); }
    catch (reason) {
        if (reason.invoice === retained.id && retained.lines[2] === 3) return 0;
        throw reason;
    }
    throw new Error('synthetic dispatch lost an exception');
}
