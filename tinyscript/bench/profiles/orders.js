/* The execution profiles' program (bench/profiles/README.md): an order book and trading desk,
 * one per session. Events arrive as JSON text carrying compact wire strings parsed with
 * RegExp: an order is placed with line items and a pricing strategy, settled asynchronously
 * through an async generator racing a timeout (Promise.race + for await), and shipped.
 * Open orders live behind a Proxy audited via Reflect; pricing and ledger aggregations are
 * compiled dynamically with new Function and invoked via Reflect.apply; event sequences are
 * produced by a regular generator (function*).
 *
 *   main(seed)     resets the book, makes 100 events from seed and delivers each one
 *   deliver(text)  one event, as JSON text
 *   summary()      a number that sums up the book, for the engines to agree on
 *   events(seed)   the 100 events main(seed) delivers, as JSON text, for a host to deliver */

const TAG_PATTERN = /^ORD-(\d+)@([a-z]{2})$/;
const LINE_PATTERN = /([a-z]+-\d+):(\d+)x(\d+)/g;
const PAY_PATTERN = /^pay#(\d+)\/(fast|slow)$/;
const REGIONS = ["us", "eu", "ap"];
const STRATEGIES = ["maker", "taker", "vwap"];

const STRATEGY_RULES = {
    maker:
        "let gross = 0, qty = 0;" +
        "for (let i = 0; i < lines.length; i++) {" +
        "  gross += lines[i].quantity * lines[i].price;" +
        "  qty += lines[i].quantity;" +
        "}" +
        "const regionAdj = region === 'eu' ? 7 : region === 'ap' ? 11 : 3;" +
        "return gross - ((gross * 2) >> 10) + qty * regionAdj;",
    taker:
        "let gross = 0, peak = 0;" +
        "for (let i = 0; i < lines.length; i++) {" +
        "  const value = lines[i].quantity * lines[i].price;" +
        "  gross += value;" +
        "  if (value > peak) peak = value;" +
        "}" +
        "return gross + ((gross * 5) >> 10) + (peak >> 4);",
    vwap:
        "let gross = 0, qty = 0;" +
        "for (let i = 0; i < lines.length; i++) {" +
        "  gross += lines[i].quantity * lines[i].price;" +
        "  qty += lines[i].quantity;" +
        "}" +
        "return gross + (qty > 0 ? Math.floor(gross / qty) : 0);",
};

const AGGREGATE_RULE =
    "let revenue = 0, unpaid = 0;" +
    "for (let i = 0; i < closed.length; i++) {" +
    "  const order = closed[i];" +
    "  revenue += order.total;" +
    "  if (order.paid < order.total) unpaid += 1;" +
    "}" +
    "return revenue + unpaid * 13 + audit.reads * 2 + audit.writes * 3 + audit.checks * 5 + audit.deletes * 7;";

let book = fresh();
const strategies = {};
let aggregateFn = null;

function fresh() {
    const open = {};
    const audit = {reads: 0, writes: 0, checks: 0, deletes: 0};
    const ledger = new Proxy(open, {
        get(target, key) {
            audit.reads += 1;
            return Reflect.get(target, key);
        },
        set(target, key, value) {
            if (!value || typeof value !== "object" || value.paid < 0) return false;
            audit.writes += 1;
            return Reflect.set(target, key, value);
        },
        has(target, key) {
            audit.checks += 1;
            return Reflect.has(target, key);
        },
        deleteProperty(target, key) {
            audit.deletes += 1;
            return Reflect.deleteProperty(target, key);
        },
    });
    return {
        open,
        ledger,
        audit,
        closed: [],
        settled: 0,
        rebates: 0,
        timedOut: 0,
        dropped: 0,
    };
}

function strategyFor(name) {
    let fn = strategies[name];
    if (fn === undefined) {
        const rule = STRATEGY_RULES[name] || STRATEGY_RULES.maker;
        fn = new Function("lines", "region", rule);
        strategies[name] = fn;
    }
    return fn;
}

function aggregator() {
    if (aggregateFn === null) {
        aggregateFn = new Function("closed", "audit", AGGREGATE_RULE);
    }
    return aggregateFn;
}

function parseLines(spec) {
    const lines = [];
    LINE_PATTERN.lastIndex = 0;
    let match;
    while ((match = LINE_PATTERN.exec(spec)) !== null) {
        lines.push({sku: match[1], quantity: Number(match[2]), price: Number(match[3])});
    }
    return lines;
}

async function* settlementSteps(orderID, amount, slow) {
    const answer = new Promise((resolve) => resolve(amount));
    const timeout = new Promise((resolve) => resolve(-1));
    const settled = await Promise.race(slow ? [timeout, answer] : [answer, timeout]);
    yield {kind: "settlement", order: orderID, amount: settled};
    if (settled >= 0) {
        const rebate = await Promise.resolve((settled * 3) >> 10);
        yield {kind: "cleared", order: orderID, rebate};
    }
}

async function settle(orderID, amount, slow) {
    for await (const step of settlementSteps(orderID, amount, slow)) {
        if (step.kind === "settlement") {
            if (step.amount < 0 || !(step.order in book.ledger)) {
                book.timedOut += 1;
            } else {
                const order = book.ledger[step.order];
                order.paid += step.amount;
                book.settled += step.amount;
            }
        } else if (step.kind === "cleared" && step.order in book.ledger) {
            book.rebates += step.rebate;
        }
    }
}

function apply(event) {
    switch (event.type) {
        case "placed": {
            const tag = TAG_PATTERN.exec(event.tag);
            const lines = parseLines(event.spec);
            if (tag === null || lines.length === 0) {
                book.dropped += 1;
                return;
            }
            const id = "o" + tag[1];
            book.ledger[id] = {
                id,
                region: tag[2],
                strategy: event.strategy,
                lines,
                paid: 0,
            };
            return;
        }
        case "paid": {
            const parsed = PAY_PATTERN.exec(event.wire);
            if (parsed === null) {
                book.dropped += 1;
                return;
            }
            settle(event.order, Number(parsed[1]), parsed[2] === "slow");
            return;
        }
        case "shipped": {
            if (!(event.order in book.ledger)) {
                book.dropped += 1;
                return;
            }
            const order = book.ledger[event.order];
            delete book.ledger[event.order];
            const priced = Reflect.apply(strategyFor(order.strategy), null, [order.lines, order.region]);
            book.closed.push({
                id: order.id,
                region: order.region,
                strategy: order.strategy,
                total: priced,
                paid: order.paid,
                skus: order.lines.map((line) => line.sku).sort().join(","),
            });
            return;
        }
    }
}

export function deliver(text) {
    if (typeof text !== "string" || text.length === 0) return Object.keys(book.open).length;
    apply(JSON.parse(text));
    return Object.keys(book.open).length;
}

export function summary() {
    const score = Reflect.apply(aggregator(), null, [book.closed, book.audit]);
    const pending = Object.values(book.open).reduce((sum, order) => sum + order.lines.length, 0);
    return score + book.settled * 3 + book.rebates * 5 + book.timedOut * 7 + book.dropped * 11 + pending * 17 + JSON.stringify(book.closed).length;
}

/* A 32-bit linear congruential generator, so every engine makes the same events. */
function generator(seed) {
    let state = seed >>> 0;
    return (limit) => {
        state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
        return state % limit;
    };
}

function* eventSequence(seed) {
    const next = generator(seed);
    for (let index = 0; index < 100; ++index) {
        const number = index >> 2;
        const order = "o" + number;
        switch (index & 3) {
            case 0: {
                const parts = [];
                for (let i = next(4) + 1; i > 0; --i) {
                    parts.push("sku-" + next(50) + ":" + (next(5) + 1) + "x" + (next(9000) + 100));
                }
                yield {
                    type: "placed",
                    tag: "ORD-" + number + "@" + REGIONS[next(REGIONS.length)],
                    strategy: STRATEGIES[next(STRATEGIES.length)],
                    spec: parts.join(";"),
                };
                break;
            }
            case 1:
            case 2:
                yield {
                    type: "paid",
                    order,
                    wire: "pay#" + next(20000) + "/" + (next(4) === 0 ? "slow" : "fast"),
                };
                break;
            default:
                yield {type: "shipped", order};
                break;
        }
    }
}

export function events(seed) {
    const texts = [];
    for (const item of eventSequence(seed)) texts.push(JSON.stringify(item));
    return texts;
}

export function main(seed) {
    book = fresh();
    for (const item of eventSequence(seed)) deliver(JSON.stringify(item));
    return Object.keys(book.open).length;
}
