// A Proxy receiver forces Array.prototype.map through builtins/array.ts, not its C fast path.
export async function main() {
    const quantities = new Proxy([2, 3, 5], {});
    const orders = quantities.map((quantity) => quantity * 4);
    console.log(orders.join(','));
    await new Promise((resolve) => setTimeout(resolve, 0));
    console.log('order total', orders.reduce((total, amount) => total + amount, 0));
    return 0;
}
