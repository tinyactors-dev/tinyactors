// Callbacks the runtime calls back into: a sort comparator, a getter, toString and valueOf reached by
// conversions, reduce, and a Map's forEach.
class Money {
    constructor(cents) { this.cents = cents; }
    get dollars() { return this.cents / 100; }
    valueOf() { return this.cents; }
    toString() { return `$${this.dollars.toFixed(2)}`; }
}

export function main() {
    const prices = [new Money(1250), new Money(399), new Money(10000), new Money(5)];
    prices.sort((a, b) => a - b);
    const total = prices.reduce((sum, money) => sum + money, 0);
    const labels = prices.map(String);
    const byLabel = new Map(prices.map((money) => [`${money}`, money.cents]));
    const seen = [];
    byLabel.forEach((cents, label) => seen.push(`${label}=${cents}`));
    return `${labels.join(" ")} | ${total} | ${seen.join(",")} | ${prices[2].dollars}`;
}
