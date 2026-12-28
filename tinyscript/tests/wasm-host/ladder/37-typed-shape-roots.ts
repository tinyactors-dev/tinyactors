// Typed shape reads may fall back to accessors and reenter guest code. Locals needed after a
// read must stay rooted across the call; values dead after it need no shadow slot.
interface Line { qty: number; cents: number; }

function churn(n: number) {
    let order = { id: `churn-${n}`, lines: [n, n + 1, n + 2] };
    for (let i = 0; i < 12; i++) order = { id: order.id, lines: [order.lines[0] + i, i] };
    return order.lines[0];
}

function lineWithGetter(): Line {
    const line: Line = { qty: 3, cents: 4 };
    Object.defineProperty(line, 'cents', { get() { churn(10); return 7; } });
    return line;
}

function lineThatThrows(): Line {
    const line: Line = { qty: 3, cents: 4 };
    Object.defineProperty(line, 'cents', { get() { churn(20); throw new Error('getter-stop'); } });
    return line;
}

function price(line: Line): number { return line.qty * line.cents + 5; }

function combine(a: any, b: any) { return [a.id, a.value, b]; }

function firstArgumentOnly(line: Line) {
    const temp = { id: 'temp-argument', value: 21 };
    return combine(temp, line.cents);
}

function secondArgument(line: Line) {
    const kept = { id: 'second-argument', value: 22 };
    return combine(line.cents, kept);
}

function pricedWithGetter(line: Line) {
    const kept = { id: 'kept-getter', value: 11 };
    const qty = line.qty;
    try {
        const cents = line.cents;
        return [kept.id, kept.value, qty, cents, price(line)];
    } catch (error) {
        return ['caught', kept.id, kept.value, (error as Error).message];
    }
}

function pricedThatThrows(line: Line) {
    const kept = { id: 'kept-throw', value: 12 };
    try {
        return [kept.id, price(line)];
    } catch (error) {
        return ['caught', kept.id, kept.value, (error as Error).message];
    }
}

export function main() {
    return [price({ qty: 5, cents: 6 }), pricedWithGetter(lineWithGetter()), pricedThatThrows(lineThatThrows()),
        firstArgumentOnly(lineWithGetter()), secondArgument(lineWithGetter())];
}
