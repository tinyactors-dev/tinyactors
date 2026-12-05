// A function declared in a block is made as its block is entered (14.2.3): callable before its
// declaration there, and a new one each time a loop's body runs.
function outer(flag) {
    if (flag) {
        const early = inner();
        function inner() { return 5; }
        return early + inner();
    }
    return 0;
}

function counts() {
    let total = 0;
    for (let round = 0; round < 3; round += 1) {
        function step() { return round + 1; }
        total += step();
    }
    return total;
}

export function main() {
    if (outer(true) !== 10 || outer(false) !== 0) return 1;
    if (counts() !== 6) return 2;
    return 0;
}
