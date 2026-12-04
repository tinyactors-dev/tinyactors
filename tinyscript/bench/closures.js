/* A stream keeps its highest acknowledged offset between deliveries. */
function makeAcknowledger(first) {
    let high = first;
    return offset => {
        if (offset > high) high = offset;
        return high;
    };
}

export function main() {
    const acknowledge = makeAcknowledger(0);
    let sum = 0;
    for (let i = 0; i < 10000; i++) {
        const offset = i % 4 === 3 ? i - 2 : i;
        sum += Number(acknowledge(offset));
    }
    return sum;
}
