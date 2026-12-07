// A program whose heap grows well past an invocation's opening block (tests/embedding/heap.c growing_invocation).
export function main() {
  const orders = [];
  for (let i = 0; i < 20000; i++) orders.push("order-" + i);
  return orders.join(",").length;
}
