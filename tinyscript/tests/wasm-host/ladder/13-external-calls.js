// Callbacks the runtime's natives call, run by the engine (tinyscript.call): a checkout's line items
// mapped, filtered, sorted and reduced, a callback that calls back into the runtime, one that
// throws out of a driver to a catch in the module, one whose throw a promise turns into a
// rejection, and callbacks that update the module's bindings from a generator's run.
let audited = 0;
const log = [];

function price(line) { audited++; return line.quantity * line.unit; }

function* batches(lines) {
    for (const size of [2, 3]) {
        yield lines.slice(0, size).map((line) => { audited++; return line.sku; }).join('+');
    }
}

export async function main() {
    const lines = [
        { sku: 'tea', quantity: 3, unit: 4.5 }, { sku: 'mug', quantity: 1, unit: 12 },
        { sku: 'jam', quantity: 2, unit: 6 }, { sku: 'pot', quantity: 1, unit: 30 },
    ];
    const totals = lines.map(price);
    const nested = lines.map((line) => [line.sku].concat(lines.filter((other) => other.unit < line.unit).map((other) => other.sku)));
    const sorted = lines.slice().sort((a, b) => b.quantity * b.unit - a.quantity * a.unit).map((line) => line.sku);
    const sum = totals.reduce((total, amount) => total + amount, 0);
    let refused = 'none';
    try {
        lines.forEach((line) => { if (line.unit > 20) throw new RangeError(`over limit: ${line.sku}`); });
    } catch (error) {
        refused = `${error.name}: ${error.message}`;
    }
    const rejected = await new Promise(() => { throw new TypeError('no stock'); }).catch((error) => error.message);
    const called = Math.max.apply(null, totals) + price.call(null, lines[2]);
    for (const batch of batches(lines)) log.push(batch);
    const keyed = JSON.stringify(lines[0], (key, value) => (key === 'unit' ? undefined : value));
    return { totals, nested, sorted, sum, refused, rejected, called, log, keyed, audited };
}
