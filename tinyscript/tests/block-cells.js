// A block's captured let, const, class and function bindings have cells from the block's entry
// (ECMA-262 14.2.2): a closure made before a declaration captures the binding, in its dead zone
// until the declaration runs; each entry of the block makes new bindings.
function checkout(order) {
  if (order.items.length) {
    const charge = (amount) => settle(amount + fee);
    const fee = 2;
    const settle = (total) => `${order.id} charged ${total}`;
    return charge(order.items.reduce((sum, price) => sum + price, 0));
  }
  return `${order.id} empty`;
}
function early(order) {
  {
    const peek = () => receipt;
    try { peek(); } catch (error) { return `${order} ${error.name}`; }
    const receipt = "issued";
  }
  return "unreachable";
}
function retries(count) {
  const attempts = [];
  for (let i = 0; i < count; ++i) {
    {
      const report = () => `attempt ${n}`;
      let n = i + 1;
      attempts.push(report);
    }
  }
  return attempts.map((report) => report()).join(",");
}
function ledger() {
  {
    const total = () => new Entry(5).amount + double(4);
    class Entry { constructor(amount) { this.amount = amount; } }
    function double(x) { return x * 2; }
    return total();
  }
}
function refund(kind) {
  switch (kind) {
    case "card": const route = () => `${kind} via ${gateway}`; const gateway = "acquirer"; return route();
    default: return "manual";
  }
}
{
  const greet = () => `ticket ${id}`;
  const id = 7;
  console.log(greet());
}
console.log(checkout({id: "o1", items: [10, 20]}), checkout({id: "o2", items: []}));
console.log(early("o3"), retries(3), ledger(), refund("card"), refund("cash"));
