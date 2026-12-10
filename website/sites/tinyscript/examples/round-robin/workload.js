const orderDefaults = {
  currency: 'USD',
  creditLimit: 150,
  tier: 'standard',
};

let order = null;

export function init(seed) {
  order = Object.create(orderDefaults);
  order.id = 'ord-' + seed;
  order.status = 'open';
  order.balance = 100 + (seed % 50);
  order.risk = seed % 7;
  order.count = 0;
  order.recent = [seed % 23, (seed * 3) % 29, (seed * 7) % 31];
  order.last = { seq: 0, amount: 0, ok: true };
  return order.balance + order.risk + order.id.length + order.recent.length;
}

export function tick(amount) {
  order.count += 1;
  order.balance -= amount;
  let ok = true;
  if (order.balance < 0) {
    order.balance += order.creditLimit;
    order.risk += 3;
    ok = false;
  } else if (order.risk > 0 && (order.count & 3) === 0) {
    order.risk -= 1;
  }
  order.status = order.risk >= 6 ? 'review' : order.risk >= 3 ? 'throttled' : 'open';
  order.recent[order.count % order.recent.length] = amount;
  order.last = { seq: order.count, amount, ok };
  const recentSum = order.recent[0] + order.recent[1] + order.recent[2];
  return (
    order.count +
    order.balance +
    order.risk * 16 +
    order.id.length +
    order.status.length * 4 +
    order.currency.length +
    recentSum +
    order.last.seq +
    order.last.amount +
    (order.last.ok ? 1 : 0)
  );
}
