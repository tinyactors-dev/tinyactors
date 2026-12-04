interface Entry { alpha: number; score: number; z: number; }

function make(n: number): Entry {
    return {alpha: n, score: n + 1, z: n + 2};
}

export function main() {
    let total = 0;
    for (let n = 0; n < 8000; n++) total += Number(make(n).score);
    return total;
}
