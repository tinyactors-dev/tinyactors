// A catalog the module loads before it serves orders: its top-level await waits on a timer that
// stands in for the warehouse's answer, so price() runs only once the module has finished.
const opened = Date.now();

function warehouse(): Promise<Map<string, number>> {
    return new Promise((resolve) => setTimeout(() => resolve(new Map([["mug", 12], ["poster", 30]])), 250));
}

console.log("loading catalog");
const catalog = await warehouse();
console.log(`catalog ready after ${Date.now() - opened} ms`);

export function price(): number {
    return (catalog.get("mug") ?? 0) * 2 + (catalog.get("poster") ?? 0);
}
