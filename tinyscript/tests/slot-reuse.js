// A block's let, const, class and catch slots, and a compound statement's temporaries, are reused
// after it ends; values in other slots, closures over the block's bindings and generators keep theirs.
function ledger(entries) {
    const kept = [];
    let total = 0;
    for (const entry of entries) {
        { const amount = entry.amount; total += amount; }
        { const label = `${entry.id}`; kept.push(() => label); }
        { class Line { constructor(n) { this.n = n; } } total += new Line(1).n; }
    }
    try { throw new Error("declined"); } catch (failure) { kept.push(() => failure.message); }
    try { JSON.parse("{"); } catch ({ name }) { total += name.length; }
    for (let i = 0; i < 3; ++i) { const doubled = i * 2; total += doubled; }
    for (const [key, value] of Object.entries({ a: 1, b: 2 })) { const text = key + value; total += text.length; }
    switch (entries.length) { case 2: { const extra = 100; total += extra; } default: { const other = 1000; total += other; } }
    outer: for (const x of [1, 2]) { for (const y of [10, 20]) { const sum = x + y; if (sum > 20) continue outer; total += sum; } }
    return `${total} ${kept.map(read => read()).join(",")}`;
}
function* batches(orders) {
    for (const order of orders) { const id = order.id; yield id; { const again = id * 10; yield again; } }
}
let after = 0;
{ const first = 5; after += first; }
{ const second = "7"; after += Number(second); }
console.log(ledger([{ id: 1, amount: 10 }, { id: 2, amount: 20 }]), [...batches([{ id: 3 }, { id: 4 }])].join(), after);
