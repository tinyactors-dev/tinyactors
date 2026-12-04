export function main() {
    const seen = new Set();
    let delivered = 0;
    for (let batch = 0; batch < 200; batch++) {
        seen.clear();
        for (let message = 0; message < 128; message++) {
            const id = Math.floor(message / 2);
            if (!seen.has(id)) {
                seen.add(id);
                delivered++;
            }
        }
    }
    return delivered;
}
