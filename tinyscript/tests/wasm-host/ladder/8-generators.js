// A generator and an async function: they suspend, so they run on the runtime's run loop from their
// register code (docs/wasm-host.md, suspension), and the async function's jobs run after main.
class Basket {
    constructor(...items) { this.items = items; }
    *[Symbol.iterator]() { for (const item of this.items) yield item; }
}

async function charge(order, amount) {
    const settled = await Promise.resolve(amount * 2);
    console.log(`charged ${order} ${settled}`);
    return settled;
}

export function main() {
    const items = [];
    for (const item of new Basket("apple", "pear", "fig")) items.push(item);
    charge("o-1", 21).then((total) => console.log(`total ${total}`));
    return items.join(",");
}
