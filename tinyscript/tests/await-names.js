// A property, a member, a method and a destructured key named await are names, not top-level await:
// the module stays synchronous, with no promise machinery linked in (16.2.1.5.3).
const order = { await: 7 };
class Payment { await() { return 1; } static await = 2; }
const read = order.await + new Payment().await() + Payment.await;
const { await: alias } = order;
export function main() { return read + alias; }
