// Subscriptions: generics instantiated twice (one copy each), numbers that
// stay numbers, and a record whose layout a function changes.

export type Plan = { id: string; monthly: number; seats: number };
export type Subscription = { id: string; plan: string; days: number; status: "trial" | "active" | "cancelled" };
export type Invoice = { subscription: string; amount: number };

function first<V>(items: V[]): V | undefined {
  return items[0];
}

function byId<R extends { id: string }>(rows: R[], id: string): R | undefined {
  for (const row of rows) {
    if (row.id === id) return row;
  }
  return undefined;
}

export function prorate(days: number, monthly: number): number {
  return Math.round((monthly * days) / 30 * 100) / 100;
}

export function invoice(subscription: Subscription, plans: Plan[]): Invoice {
  const plan = byId(plans, subscription.plan);
  if (plan === undefined) return { subscription: subscription.id, amount: 0 };
  if (subscription.status !== "active") return { subscription: subscription.id, amount: 0 };
  return { subscription: subscription.id, amount: prorate(subscription.days, plan.monthly * plan.seats) };
}

export function run(): number {
  const plans = [{ id: "team", monthly: 40, seats: 5 }, { id: "solo", monthly: 9, seats: 1 }];
  const subscriptions = [
    { id: "s-1", plan: "team", days: 12, status: "active" as const },
    { id: "s-2", plan: "solo", days: 30, status: "trial" as const },
  ];
  const head = first(subscriptions);
  const plan = byId(plans, "solo");
  const sub = byId(subscriptions, "s-1");
  let total = 0;
  for (const subscription of subscriptions) total += invoice(subscription, plans).amount;
  const note = { id: "n-1", text: "renewal" };
  tag(note);
  return total + (head ? head.days : 0) + (plan ? plan.seats : 0) + (sub ? sub.days : 0) + note.text.length;
}

function tag(note: { id: string }) {
  // changes the record's layout behind the type's back
  (note as any).tagged = true;
}
