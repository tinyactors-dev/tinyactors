// Top-level functions read as values: stored and called through a variable.
function normal(now) { return now + 30; }
function backedOff(now) { return now + 90; }

export function main() {
    let deadlines = 0;
    for (let tick = 0; tick < 8; tick++) {
        const policy = tick % 4 === 0 ? backedOff : normal;
        deadlines += Number(policy(tick));
    }
    if (deadlines !== 8 * 7 / 2 + 6 * 30 + 2 * 90) return 1;
    return 0;
}
