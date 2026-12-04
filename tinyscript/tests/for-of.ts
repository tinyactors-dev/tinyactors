function changed(items: number[]) {
    let count = 0;
    let sum = 0;
    for (const x of items) {
        count++;
        if (count === 1) items.push(3);
        if (count === 2) continue;
        sum += Number(x);
    }
    return sum;
}
function join(parts: string[]) {
    let out = "";
    for (const value of parts) {
        for (const ch of "ab") {
            if (ch === "b") break;
            if (value === "x") out = out + ch;
        }
    }
    return out;
}
export function main() {
    if (changed([1,2]) !== 4 || join(["x","y","x"]) !== "aa") return 1;
    const queue = [1,,3,4];
    let count = 0;
    for (let x of queue) {
        if (x === undefined) queue.length = 2;
        x = false;
        count++;
    }
    if (count !== 2 || queue[0] !== 1) return 2;
    let chars = 0;
    let units = 0;
    for (const ch of "A\uD83C\uDF1F\uD800B\uDC00") {
        chars++;
        units += ch.length;
    }
    if (chars !== 5 || units !== 6) return 3;
    for (const unused of "") return 4;
    for (const unused of []) return 5;
    let outer = 0;
    for (const n of [1,2,3])
        for (const m of [1,2]) outer += Number(n) + Number(m);
    return outer === 21 ? 0 : 6;
}
