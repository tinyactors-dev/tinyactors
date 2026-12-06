// JSON.stringify with a replacer runs in the library image, which the runtime compiles at its first use.
export function main() {
    const order = { id: 7, total: 12550, lines: [{ sku: "a", cents: 1250 }] };
    return JSON.stringify(order, (key, value) => (typeof value === "number" && key !== "id" ? value / 100 : value));
}
