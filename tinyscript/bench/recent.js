/* Maintain a sixteen-sample rolling total for a connection's latency. */
export function main() {
    const samples = [];
    let cursor = 0;
    let total = 0;
    for (let time = 0; time < 8000; time++) {
        const sample = time % 51;
        const previous = samples[cursor];
        total -= Number(previous ?? 0);
        samples[cursor] = sample;
        total += sample;
        cursor++;
        if (cursor === 16) cursor = 0;
    }
    return total;
}
