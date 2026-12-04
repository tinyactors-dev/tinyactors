/* Each partition contributes its unacknowledged count to a live dashboard. */
export function main() {
    const pending = new Map();
    for (let partition = 0; partition < 64; partition++) pending.set(partition, partition);
    let sampled = 0;
    for (let refresh = 0; refresh < 200; refresh++) {
        pending.set(refresh % 64, refresh);
        for (const count of pending.values()) sampled += Number(count);
    }
    return sampled;
}
