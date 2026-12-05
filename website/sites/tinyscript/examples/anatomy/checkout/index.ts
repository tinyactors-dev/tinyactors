// An order's checkout: a class with a getter, a generator and typed exports.
const PREFIX = "ABC-";

class Line {
  sku: string;
  cents: number;
  quantity: number;
  constructor(sku: string, cents: number, quantity: number) {
    this.sku = sku;
    this.cents = cents;
    this.quantity = quantity;
  }
  get total(): number { return this.cents * this.quantity; }
}

function* lines(count: number) {
  for (let i = 0; i < count; i++) yield new Line(`ABC-${1000 + i}`, 250 + i, 1 + (i % 3));
}

export function total(count: number): number {
  let sum = 0;
  for (const line of lines(count)) if (line.sku.startsWith(PREFIX)) sum += line.total;
  return sum;
}

export function main(): number {
  return total(4);
}
