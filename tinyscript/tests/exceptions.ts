function raise(value: any): number { throw value; }
function relay(value: any): number { return 100 + raise(value); }

export function main() {
    const item = {id: 42};
    let caught = 0;
    try {
        try {
            relay(item);
            return 1;
        } catch (error) {
            if (error !== item) return 2;
            error.id = 43;
            throw error;
        }
    } catch (error) {
        if (error !== item || item.id !== 43) return 3;
        caught++;
    }
    const error = 19;
    let read = () => 0;
    try { throw 9007199254740993n; }
    catch (error) {
        const get = () => error;
        error += 2n;
        if (get() !== 9007199254740995n) return 4;
        read = () => Number(error & 7n);
    }
    if (read() !== 3 || error !== 19) return 5;
    try { caught++; } catch { return 6; }
    for (let i = 0; i < 4; i++) {
        try { relay(undefined); } catch { if (i === 2) break; continue; }
        return 7;
    }
    if (caught !== 2) return 8;
    return 0;
}
