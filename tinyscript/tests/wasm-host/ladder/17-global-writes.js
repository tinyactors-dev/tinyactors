// Writes to the image's objects: the first (Math) makes the session's first copy of an image
// object, then the global object is read, copied by its own write, and read again. Every read
// after a write sees it.
Math.orderTax = 0.2;
const before = typeof globalThis.currency;
globalThis.currency = "EUR";
globalThis.formatTotal = (amount) => `${(amount * (1 + Math.orderTax)).toFixed(2)} ${currency}`;

export function main() {
    console.log(before, typeof currency, globalThis.currency);
    return [formatTotal(10), Object.keys(globalThis).includes("formatTotal")];
}
