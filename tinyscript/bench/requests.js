/* Each request and its delivery receipt refer to each other. Keep the last
 * receipt in each partition so a later request can read the prior offset. */
export function main() {
    const latest = [];
    let prior = 0;
    for (let offset=0; offset<8000; offset++) {
        const partition = offset % 16;
        const request = {offset};
        const receipt = {request};
        request.receipt = receipt;
        const previous = latest[partition];
        if (previous !== undefined) prior += Number(previous.request.offset);
        latest[partition] = receipt;
    }
    return prior + Number(latest[0].request.receipt.request.offset);
}
