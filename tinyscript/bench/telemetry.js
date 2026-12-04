// A subscriber counts delivered bytes and rejected frames in a telemetry feed.
export function main() {
    const frames = ['{"bytes":128}', '{"bytes":64}', '{"bytes":512}', '{"bytes":32}', '{"bytes":'];
    let bytes = 0;
    let rejected = 0;
    for (let batch = 0; batch < 64; batch++) {
        for (const frame of frames) {
            try {
                const packet = JSON.parse(frame);
                bytes += Number(packet.bytes);
            } catch (error) {
                if (error.name !== "SyntaxError") throw error;
                rejected++;
            }
        }
    }
    return bytes + rejected;
}
