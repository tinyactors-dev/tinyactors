// What the harness runs against orders.ts, plain and with its facts asserted.
const line = (sku, quantity, price) => ({ sku, quantity, price });
const orders = () => [
  { kind: "open", id: "o-1", lines: [line("tea", 2, 4.5), line("cup", 1, 12)] },
  { kind: "paid", id: "o-2", lines: [line("tea", 1, 4.5)], paidAt: 1700 },
  { kind: "refunded", id: "o-3", lines: [line("pot", 1, 30)], refund: 30 },
];

export const scenarios = (m) => [
  ["demo", () => m.demo()],
  ["report", () => m.report(orders())],
  ["balance of each", () => orders().map((order) => m.balance(order))],
  ["label of each", () => orders().map((order) => m.label(order))],
  ["summarize", () => m.summarize(orders()[1])],
  // the same data built by other code in another key order: every check fails, the generic path runs
  ["another key order", () => m.subtotal({ id: "o-9", lines: [{ price: 2, quantity: 3, sku: "x" }], kind: "open" })],
  ["a line with a string price", () => m.subtotal({ kind: "open", id: "o-8", lines: [line("x", 2, "3")] })],
];
