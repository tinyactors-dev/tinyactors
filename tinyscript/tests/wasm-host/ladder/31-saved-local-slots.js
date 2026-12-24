// Disjoint saved lifetimes can share storage, but a dead write, a loop's next iteration,
// default initialization or an exceptional successor must not overwrite another live value.
function echo(value, depth) {
    if (depth) return echo(value, depth - 1);
    return value;
}

function check(value) {
    if (!value) throw new Error('saved local slot');
}

function* checkout(seed) {
    let defaultValue;
    let previous = { id: seed };
    echo(previous, 2);
    yield previous.id;
    check(previous.id === seed);
    previous = { id: 'dead-write' };

    const receipt = { id: `${seed}:receipt` };
    echo(receipt, 2);
    yield receipt.id;
    previous = { id: 'dead-again' };
    echo(previous, 2);
    check(receipt.id === `${seed}:receipt` && defaultValue === undefined);

    let total = 0;
    for (let index = 0; index < 4; ++index) {
        const order = { id: index + seed };
        echo(order, 2);
        yield order.id;
        total += order.id;
    }
    const kept = { id: 'caught' };
    try {
        echo(kept, 2);
        yield 'throw';
    } catch (error) {
        echo(error, 2);
        check(kept.id === 'caught' && error.id === 'declined');
        yield kept.id;
    } finally {
        echo(receipt, 2);
        check(receipt.id === `${seed}:receipt`);
    }
    return total;
}

export function main() {
    const results = [];
    for (let seed = 1; seed <= 3; ++seed) {
        const process = checkout(seed);
        for (let step = 0; step < 7; ++step) results.push(process.next().value);
        results.push(process.throw({ id: 'declined' }).value);
        const completed = process.next();
        check(completed.done && completed.value === 4 * seed + 6);
        results.push(completed.value);
    }
    return results;
}
