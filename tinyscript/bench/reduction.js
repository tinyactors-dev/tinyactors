/* Each telemetry batch reports the total bytes delivered across its frames. */
function addBytes(total, bytes) { return total + bytes; }

export function main() {
    const frames = [];
    for (let i = 0; i < 128; i++) frames.push(32 + i % 11);
    let bytes = 0;
    for (let batch = 0; batch < 64; batch++) {
        frames[batch] = batch * 3;
        bytes += Number(frames.reduce(addBytes, 0));
    }
    return bytes;
}
