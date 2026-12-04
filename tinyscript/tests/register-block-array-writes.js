// Two element writes of dynamic values in one loop body: each writes its own value.
export function main() {
    const source = ["x", 1, "y", true];
    const first = [0, "", 0];
    const second = [0, "", 0];
    let x = source[0], y = source[2];
    for (let i = 0; i < 3; i++) {
        first[i] = x;
        second[i] = y;
    }
    if (first.join() !== "x,x,x") return 1;
    if (second.join() !== "y,y,y") return 2;
    return 0;
}
