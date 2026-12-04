export function* main() {
    let count = 0;
    let total = 0;
    try {
        while (true) {
            let value = yield count;
            total += value;
            count++;
        }
    } finally {
        yield total;
    }
    return total;
}
