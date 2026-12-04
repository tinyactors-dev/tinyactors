function badFrame() { return JSON.parse('{"bytes":1,}'); }

export function main() {
    let count = 0;
    try { badFrame(); } catch (e) {
        if (!Error.isError(e) || Object.getPrototypeOf(e) !== SyntaxError.prototype) return 1;
        count++;
    }
    try { const a = []; a.length = 1.5; } catch (e) {
        if (e.name !== "RangeError") return 2;
        count++;
    }
    try { return 1n / 0n; } catch (e) {
        if (e.name !== "RangeError") return 3;
        count++;
    }
    try { return JSON.stringify(1n); } catch (e) {
        if (e.name !== "TypeError") return 4;
        count++;
    }
    try { return BigInt("1a"); } catch (e) {
        if (e.name !== "SyntaxError") return 5;
        count++;
    }
    try {
        const read = () => x;
        return read();
        let x = 1;
    } catch (e) {
        if (e.name !== "ReferenceError") return 6;
        count++;
    }
    return count - 6;
}
