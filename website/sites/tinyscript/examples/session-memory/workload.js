let state = null;

export function init(recordCount, seed) {
  const orders = [];
  let totalCents = 0;
  for (let i = 0; i < recordCount; i++) {
    const id = seed * 100000 + i;
    const priceCents = 1250 + ((id * 37) % 8500);
    const qty = 1 + (i % 5);
    const status = (i & 1) === 0 ? 'open' : 'pending';
    orders.push({
      id: 'ord-' + id,
      sku: 'SKU-' + (1000 + (id % 9000)),
      customer: 'acct-' + (100 + (seed % 900)) + '-' + (i % 50),
      qty,
      priceCents,
      status,
      note: 'order ' + id + ' batch ' + seed + ' priority ' + (i % 4),
    });
    totalCents += priceCents * qty;
  }
  state = { seed, revision: 0, totalCents, orders };
  return totalCents;
}

export function mutate(round) {
  const orders = state.orders;
  const count = orders.length;
  let delta = 0;
  const stride = count >= 10 ? 10 : 1;
  for (let i = round % stride; i < count; i += stride) {
    const order = orders[i];
    order.qty += 1;
    order.status = (round & 1) === 0 ? 'packed' : 'review';
    order.note = 'rev-' + round + ' ' + order.id + ' qty ' + order.qty;
    delta += order.priceCents;
  }
  state.revision += 1;
  state.totalCents += delta;
  return state.totalCents + state.revision;
}

export function payloadBytes() {
  return JSON.stringify(state).length;
}
