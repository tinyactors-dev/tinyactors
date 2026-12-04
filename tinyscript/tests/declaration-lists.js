let timeline = 0, token = stamp(1), accepted = stamp(2);
const total = token + accepted, ceiling = total * 2;

function stamp(n) {
    timeline = timeline * 10 + n;
    return n;
}

function readPair(a, b) { return a + b; }

function block() {
    const point = [stamp(3), stamp(4)], value = readPair(point[0], point[1]);
    let first = value, idle, second = first + 2;
    if (idle !== undefined || first !== 7 || second !== 9) return 1;
    first = 'ready';
    if (first !== 'ready') return 2;
    try {
        const previous = later, later = stamp(8);
        return 3;
    } catch (e) { if (e.name !== 'ReferenceError') return 4; }
    try {
        const before = () => future, call = before(), future = stamp(9);
        return 5;
    } catch (e) { if (e.name !== 'ReferenceError') return 6; }
    {
        const get = () => second, second = 17;
        if (get() !== 17) return 7;
    }
    return 0;
}

function loop() {
    const reads = [];
    for (let cursor = 0, cost = 1, initial = () => cost; cursor < 3; cursor++, cost = readPair(cost, 2)) {
        reads.push([initial, () => cursor, () => cost]);
        cost++;
    }
    if (reads[0][0]() !== 1 || reads[2][0]() !== 1) return 1;
    if (reads[0][1]() !== 0 || reads[2][1]() !== 2) return 2;
    if (reads[0][2]() !== 2 || reads[2][2]() !== 8) return 3;
    try {
        for (let start = end, end = 2; start < end; start++) {}
        return 4;
    } catch (e) { if (e.name !== 'ReferenceError') return 5; }
    return 0;
}

export function main() {
    if (timeline !== 12 || ceiling !== 6) return 1;
    const blockResult = block(), loopResult = loop();
    if (timeline !== 1234) return 2;
    return blockResult || loopResult;
}
