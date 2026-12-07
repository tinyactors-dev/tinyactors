// A realm whose heap is the host allocator's (tests/embedding/heap.c, growing_heap).

// One call parses a model response many times the heap's opening size.
export function parse(text: string): number {
    const response = JSON.parse(text);
    let total = 0;
    for (const choice of response.choices) total += choice.index;
    return total + response.choices.length;
}

// Keeps count sessions' worth of rows alive, then checks every one survived the heap's moves.
export function keep(count: number): number {
    const rows = [];
    for (let i = 0; i < count; ++i) rows.push({ id: i, label: "order " + i, lines: [i, i + 1] });
    let sum = 0;
    for (const row of rows) sum += row.id + row.lines[1] - row.label.length;
    return sum;
}

// ToString of an array whose text is far larger than the gap: written again in an overflow block.
export function listed(count: number): number {
    const ids: number[] = [];
    for (let i = 0; i < count; ++i) ids.push(100000 + i);
    return String(ids).length;
}

// String results larger than the heap's gap: each takes an overflow block in one call.
export function text(count: number): number {
    const word = "x".repeat(count);
    const doubled = word.replaceAll("x", "xX");
    const upper = doubled.toUpperCase();
    const joined = String.raw({ raw: [upper, doubled] }, "-");
    const both = joined + doubled + upper;
    return both.length + (upper.indexOf("x") === -1 ? 0 : 1000000000);
}


// A record made key by key, so it takes layouts of the session's own.
export function makeOrder(id: number): { [key: string]: number } {
    const made: { [key: string]: number } = {};
    made.id = id;
    made.lines = 2;
    made.total = id * 2;
    made.paid = 1;
    return made;
}

// The sum of an order's values.
export function orderTotal(made: { [key: string]: number }): number {
    return made.id + made.lines + made.total + made.paid;
}

// A label appended past the heap's gap: the concatenation's buffer takes a block with room to spare.
export function appended(count: number): string {
    return "x".repeat(count) + "y";
}

// A log line from a session whose heap was packed at its last park: it makes no handle, so the
// message finds no gap to fill.
export function noted(id: number): number {
    console.log(id);
    return id;
}

// A ledger kept between calls, its heap packed at each park: its entries refer to it, and it to
// its last entry and to its entries (tests/embedding/heap.c, pinned_and_young).
export function openLedger(sum: number): { [key: string]: unknown } {
    const ledger: { [key: string]: unknown } = { name: "ledger", entries: [], last: null, sum, posted: 0 };
    return ledger;
}

// Posts the ledger's next entry, whose amount is its number.
export function post(ledger: { [key: string]: unknown }): number {
    const amount = (ledger.posted as number) + 1;
    ledger.posted = amount;
    const entries = ledger.entries as { [key: string]: unknown }[];
    const entry: { [key: string]: unknown } = { amount, ledger, note: "entry" };
    entries.push(entry);
    ledger.last = entry;
    ledger.sum = (ledger.sum as number) + amount;
    return entries.length;
}

// The sum of the entries, each checked to refer to its ledger; -1 when one does not.
export function audit(ledger: { [key: string]: unknown }): number {
    let sum = 0;
    for (const entry of ledger.entries as { [key: string]: unknown }[]) {
        if (entry.ledger !== ledger || entry.note !== "entry") return -1;
        sum += entry.amount as number;
    }
    const last = ledger.last as { [key: string]: unknown };
    return sum === ledger.sum && last.ledger === ledger ? sum : -1;
}

// Drops all but the last entry, and the ledger's first name: dead bytes among the old payloads.
export function settle(ledger: { [key: string]: unknown }): number {
    const entries = ledger.entries as { [key: string]: unknown }[];
    const last = entries[entries.length - 1];
    ledger.entries = [last];
    ledger.sum = last.amount;
    ledger.name = "settled " + "x".repeat(64);
    return 1;
}

// Posts the ledger's next entry, its note "entry " and its amount: a number's text made in a packed
// heap, sized to its result rather than a block of the overflow path's opening size.
export function postNoted(ledger: { [key: string]: unknown }): number {
    const amount = (ledger.posted as number) + 1;
    ledger.posted = amount;
    const entries = ledger.entries as { [key: string]: unknown }[];
    entries.push({ amount, ledger, note: "entry " + amount });
    return entries.length;
}
