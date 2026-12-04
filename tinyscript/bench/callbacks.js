/* Each event selects the policy that computes its next delivery time. */
function normal(now) { return now + 30; }
function backedOff(now) { return now + 90; }

export function main() {
    let deadlines = 0;
    for (let tick = 0; tick < 10000; tick++) {
        const policy = tick % 4 === 0 ? backedOff : normal;
        deadlines += Number(policy(tick));
    }
    return deadlines;
}
