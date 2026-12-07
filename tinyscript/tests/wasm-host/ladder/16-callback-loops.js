// Callbacks the engine runs from the runtime's own loops (forEach, map, reduce, sort, a Map's and a
// Set's forEach, a typed array's map): each changes the list, allocates or throws mid-loop, so the
// loop reads its list again after every call and a throw leaves it.
const lines = [{ sku: 'tea', qty: 2 }, { sku: 'mug', qty: 1 }, { sku: 'pot', qty: 1 }];
const picked = [];
lines.forEach((line, i) => {
    picked.push(line.sku);
    if (i === 0) lines.push({ sku: 'lid', qty: 4 });
    if (i === 1) lines.pop();
});
console.log(picked.join(','), lines.length);

const prices = { tea: 4, mug: 9, pot: 30 };
console.log(lines.map(function (line) { return line.qty * this[line.sku]; }, prices).join(','));

const receipts = [];
console.log([5, 6].map(total => {
    for (let i = 0; i < 2000; i++) receipts.push({ id: i, note: 'receipt ' + i });
    return total + receipts.length;
}).join(','));

try {
    lines.forEach(line => { if (line.sku === 'mug') throw new Error('out of stock: ' + line.sku); });
} catch (error) { console.log(error.message); }

console.log([30, 4, 9, 120].sort((a, b) => a - b).join(','));
try { [3, 1, 2].sort(() => { throw new TypeError('no ordering'); }); } catch (error) { console.log(error.name, error.message); }

const orders = new Map([[1, 'open'], [2, 'paid']]);
orders.forEach((status, id) => {
    if (id === 1) { orders.delete(2); orders.set(3, 'shipped'); }
    console.log(id, status);
});
const queue = new Set([1]);
let retries = 0;
queue.forEach(id => { if (retries++ < 3) queue.add(id + 1); });
console.log([...queue].join(','));

console.log([10, 20, 30, 40].reduce((sum, amount, i, all) => { if (i === 1) all.length = 3; return sum + amount; }));
console.log(Array.from(new Int32Array([4, 5, 6]).map(cents => cents * 2)).join(','));
function count(a, b) { return arguments.length; }
console.log([7].map(count).join(','), [1, 2].map((...rest) => rest.length).join(','));
