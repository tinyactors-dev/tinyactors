// Function.prototype.toString gives a source function's text in every image, compiled with -g or
// not (d-tostring-sources): declarations, arrows, classes and methods from their first token, a
// static method's after static; a function of the library prints as a built-in does.
function settle(order) { return order.total; }
const refund = (order) => -order.total;
class Ledger { /* entries */ record(entry) { return entry; } static open() { return new Ledger(); } get size() { return 0; } }
new Promise((resolve) => {
  console.log(String(settle), String(refund), String(Ledger.prototype.record), String(Ledger.open));
  console.log(String(Object.getOwnPropertyDescriptor(Ledger.prototype, "size").get), String(resolve));
  resolve();
});
