// Moderate synchronous recursion before await preserves the async result.
async function invoice(n) {
    return n ? 1 + await invoice(n - 1) : 0;
}

export async function main() {
    return await invoice(64);
}
