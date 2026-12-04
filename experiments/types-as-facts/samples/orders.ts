// Orders: a discriminated union, the utility types over it, and the
// type-level programs the proposal's table names. Probe* aliases are
// evaluated by P_t and compared with tsc's answer.

export type Line = { sku: string; quantity: number; price: number };
export type OpenOrder = { kind: "open"; id: string; lines: Line[] };
export type PaidOrder = { kind: "paid"; id: string; lines: Line[]; paidAt: number };
export type RefundedOrder = { kind: "refunded"; id: string; lines: Line[]; refund: number };
export type Order = OpenOrder | PaidOrder | RefundedOrder;
export type Status = Order["kind"];
export type Summary = Pick<PaidOrder, "id" | "paidAt">;

// type-level programs
type Reverse<L extends unknown[]> = L extends [infer H, ...infer R] ? [...Reverse<R>, H] : [];
type Item<A> = A extends (infer E)[] ? E : never;
type IsText<X> = X extends string ? true : false;
type OrderEvent = `order.${Status}`;
type Topic<E> = E extends `order.${infer S}` ? S : never;
type Count<L extends unknown[]> = L extends unknown[] ? Count<[...L, 0]> : never;
type Length<L extends unknown[], N extends unknown[] = []> = L extends [unknown, ...infer R] ? Length<R, [...N, 0]> : N["length"];
type Draft = Partial<Omit<OpenOrder, "kind">>;
type Totals = Record<Status, number>;
type Fixed = Required<Draft>;
type Handler = (order: Order) => number;

type ProbeReverse = Reverse<[1, 2, 3]>;
type ProbeItem = Item<Order[]>;
type ProbeIsText = IsText<"open" | 42 | string>;
type ProbeEvent = OrderEvent;
type ProbeTopic = Topic<"order.paid" | "order.refunded" | "invoice.sent">;
type ProbeStatus = Status;
type ProbeSummary = Summary;
type ProbeDraft = Draft;
type ProbeFixed = Fixed;
type ProbeTotals = Totals;
type ProbeLength = Length<[1, 2, 3, 4, 5, 6, 7, 8, 9, 10]>;
type ProbeReturn = ReturnType<Handler>;
type ProbeParams = Parameters<Handler>;
// @ts-expect-error: tsc gives up too (TS2589), and the type is any
type ProbeLoop = Count<[]>;

export function lineTotal(line: Line): number {
  return line.quantity * line.price;
}

export function subtotal(order: Order): number {
  let sum = 0;
  for (const line of order.lines) {
    sum += lineTotal(line);
  }
  return sum;
}

export function balance(order: Order): number {
  switch (order.kind) {
    case "open":
      return subtotal(order);
    case "paid":
      return 0;
    case "refunded":
      return -order.refund;
  }
}

export function summarize(order: PaidOrder): Summary {
  const summary: Summary = { id: order.id, paidAt: order.paidAt };
  return summary;
}

export function label(order: Order): string {
  if (order.kind === "paid") {
    return `${order.id} paid at ${order.paidAt}`;
  }
  return `${order.id} ${order.kind}`;
}

export function report(orders: Order[]) {
  const totals = { open: 0, paid: 0, refunded: 0 };
  for (const order of orders) {
    if (order.kind === "open") totals.open += subtotal(order);
    else if (order.kind === "paid") totals.paid += subtotal(order);
    else totals.refunded += order.refund;
  }
  return totals;
}

export function demo() {
  const order: Order = {
    kind: "open",
    id: "o-1",
    lines: [{ sku: "tea", quantity: 2, price: 4.5 }, { sku: "cup", quantity: 1, price: 12 }],
  };
  const paid = { kind: "paid" as const, id: "o-2", lines: [{ sku: "tea", quantity: 1, price: 4.5 }], paidAt: 1700 };
  return [balance(order), balance(paid), label(paid), summarize(paid).paidAt];
}
