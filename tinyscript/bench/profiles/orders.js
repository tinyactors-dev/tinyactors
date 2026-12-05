/* The execution profiles' program (bench/profiles/README.md): an order book, one per session.
 * Events arrive as JSON text, as a host hands them over: an order is placed with its lines,
 * paid and shipped. A payment provider's answer races a timeout (Promise.race), and whichever
 * settles first decides the payment. Events can arrive out of order; an event for an order
 * the book does not hold is counted and dropped.
 *
 *   main(seed)     resets the book, makes 100 events from seed and delivers each one
 *   deliver(text)  one event, as JSON text
 *   summary()      a number that sums up the book, for the engines to agree on
 *   events(seed)   the 100 events main(seed) delivers, as JSON text, for a host to deliver */

let book = fresh();

function fresh() {
    return {open: {}, closed: [], settled: 0, timedOut: 0, dropped: 0};
}

function total(lines) {
    let sum = 0;
    for (const line of lines) sum += line.quantity * line.price;
    return sum;
}

function settle(event) {
    const answer = new Promise((resolve) => resolve(event.amount));
    const timeout = new Promise((resolve) => resolve(-1));
    return Promise.race(event.slow ? [timeout, answer] : [answer, timeout]).then((amount) => {
        const order = book.open[event.order];
        if (amount < 0 || order === undefined) book.timedOut += 1;
        else {
            order.paid += amount;
            book.settled += amount;
        }
    });
}

function apply(event) {
    const order = book.open[event.order];
    switch (event.type) {
        case "placed":
            book.open[event.order] = {
                id: event.order,
                lines: event.lines.map((line) => ({sku: line.sku, quantity: line.quantity, price: line.price})),
                paid: 0,
            };
            return;
        case "paid":
            settle(event);
            return;
        case "shipped":
            if (order === undefined) {
                book.dropped += 1;
                return;
            }
            delete book.open[event.order];
            book.closed.push({id: order.id, total: total(order.lines), paid: order.paid, skus: order.lines.map((line) => line.sku).sort().join(",")});
            return;
    }
}

export function deliver(text) {
    apply(JSON.parse(text));
    return Object.keys(book.open).length;
}

export function summary() {
    let revenue = 0;
    let unpaid = 0;
    for (const order of book.closed) {
        revenue += order.total;
        if (order.paid < order.total) unpaid += 1;
    }
    const pending = Object.values(book.open).reduce((sum, order) => sum + order.lines.length, 0);
    return revenue + book.settled * 3 + book.timedOut * 7 + book.dropped * 11 + unpaid * 13 + pending * 17 + JSON.stringify(book.closed).length;
}

/* A 32-bit linear congruential generator, so every engine makes the same events. */
function generator(seed) {
    let state = seed >>> 0;
    return (limit) => {
        state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
        return state % limit;
    };
}

function event(next, index) {
    const order = "o" + (index >> 2);
    switch (index & 3) {
        case 0: {
            const lines = [];
            for (let i = next(4) + 1; i > 0; --i) lines.push({sku: "sku-" + next(50), quantity: next(5) + 1, price: next(9000) + 100});
            return {type: "placed", order, lines};
        }
        case 1:
        case 2:
            return {type: "paid", order, amount: next(20000), slow: next(4) === 0};
        default:
            return {type: "shipped", order};
    }
}

export function events(seed) {
    const next = generator(seed);
    const texts = [];
    for (let index = 0; index < 100; ++index) texts.push(JSON.stringify(event(next, index)));
    return texts;
}

export function main(seed) {
    book = fresh();
    const next = generator(seed);
    for (let index = 0; index < 100; ++index) deliver(JSON.stringify(event(next, index)));
    return Object.keys(book.open).length;
}
