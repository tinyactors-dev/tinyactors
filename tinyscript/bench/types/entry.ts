interface Entry { alpha: number; score: number; z: number; }
function increment<T extends Entry>(p:T) { return p.score += 1; }
export function main() {
    const row = {alpha: 8, score: 0, z: 2};
    for (let i = 0; i < 10000; i += 1) increment(row);
    return row.score;
}
