export function main() {
    const offsets = new Map();
    let accepted = 0;
    for (let delivery = 0; delivery < 200; delivery++) {
        const offset = Math.floor(delivery / 2);
        for (let partition = 0; partition < 64; partition++) {
            if (offsets.get(partition) !== offset) {
                offsets.set(partition, offset);
                accepted++;
            }
        }
    }
    return accepted;
}
