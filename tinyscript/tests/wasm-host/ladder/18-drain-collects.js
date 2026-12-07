// Promise jobs, each the module's callback, that make an order's lines and drop them: more than
// the runtime's heap holds at once, so the drain after main collects between them.
let fulfilled = 0;

function lines(order) {
    const made = [];
    for (let i = 0; i < 2000; i++) made.push({ sku: `sku-${order}-${i}`, quantity: i % 3 });
    return made;
}

export function main() {
    let chain = Promise.resolve();
    for (let order = 0; order < 3000; order++) chain = chain.then(() => { fulfilled += lines(order).length; });
    chain.then(() => console.log('fulfilled', fulfilled));
    return 'queued';
}
