// A generator and an async function: they suspend, which the engine's frames cannot (docs/wasm-host.md,
// suspension).
class Basket {
    constructor(...items) { this.items = items; }
    *[Symbol.iterator]() { for (const item of this.items) yield item; }
}

export function main() {
    const items = [];
    for (const item of new Basket("apple", "pear", "fig")) items.push(item);
    return items.join(",");
}
