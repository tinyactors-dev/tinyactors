// Async creation must leave the engine before its driver starts the next guest activation.
async function invoice(n) {
    return n ? 1 + await invoice(n - 1) : 0;
}

export async function main() {
    return await invoice(3500);
}
