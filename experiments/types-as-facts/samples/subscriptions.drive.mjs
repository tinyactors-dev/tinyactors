// What the harness runs against subscriptions.ts.
const plans = () => [{ id: "team", monthly: 40, seats: 5 }];

export const scenarios = (m) => [
  ["run", () => m.run()],
  ["invoice, active", () => m.invoice({ id: "s-9", plan: "team", days: 10, status: "active" }, plans())],
  ["invoice, unknown plan", () => m.invoice({ id: "s-9", plan: "solo", days: 10, status: "active" }, plans())],
  ["invoice, cancelled", () => m.invoice({ id: "s-9", plan: "team", days: 10, status: "cancelled" }, plans())],
  ["prorate", () => m.prorate(15, 30)],
];
