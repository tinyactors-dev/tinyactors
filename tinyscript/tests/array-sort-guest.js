// Array.prototype.sort and toSorted without a comparator where a step meets guest code, as an
// order list does: orders whose toString names their key, a list with a getter and setter for an
// index and holes, a prototype getter filling a hole, and a comparator answering with an object.
// Returns 0, or the number of the first check that failed.
class Order {
  constructor(id) { this.id = id; }
  toString() { calls++; return this.id; }
}
let calls = 0;

export function main() {
  const b = new Order("b2"), a = new Order("a1"), c = new Order("c3");
  const orders = [b, "b1", c, a, undefined];
  if (orders.sort() !== orders) return 1;
  if (orders[0] !== a || orders[1] !== "b1" || orders[2] !== b || orders[3] !== c || orders[4] !== undefined || calls < 3) return 2;
  const sorted = [c, b, a].toSorted();
  if (sorted[0] !== a || sorted[2] !== c) return 3;

  // An index's getter is read once and its setter takes the sorted value; holes go last and are deleted.
  let read = 0, written;
  const book = ["c", , "a"];
  Object.defineProperty(book, 0, { get() { read++; return "b"; }, set(value) { written = value; }, configurable: true });
  book.sort();
  if (read !== 1 || written !== "a" || book[1] !== "b" || 2 in book || book.length !== 3) return 4;

  // An accessor of the prototype fills a hole, and its setter takes the value sorted there.
  let passed;
  const ledger = [3, , 1];
  Object.setPrototypeOf(ledger, Object.create(Array.prototype, { 1: { get() { return 2; }, set(value) { passed = value; }, configurable: true } }));
  ledger.sort();
  if (ledger.hasOwnProperty(1) || passed !== 2 || ledger[0] !== 1 || ledger[2] !== 3) return 5;

  // A comparator's answer that is an object converts through its valueOf.
  const totals = [3, 1, 2].sort((x, y) => ({ valueOf() { return y - x; } }));
  if (totals.join() !== "3,2,1") return 6;

  // A Symbol cannot be converted; a comparator that makes a hole non-configurable makes its delete fail.
  let failed = "";
  try { [Symbol("s"), new Order("x")].sort(); } catch (error) { failed = error.name; }
  if (failed !== "TypeError") return 7;
  const tail = new Array(3);
  tail[0] = 2;
  tail[1] = 1;
  failed = "";
  try { tail.sort((x, y) => { Object.defineProperty(tail, "2", { value: 0, configurable: false, writable: true }); return x - y; }); }
  catch (error) { failed = error.name; }
  if (failed !== "TypeError" || tail.join() !== "1,2,0") return 8;

  // A long list keys each order once, in bounded steps.
  const many = [];
  for (let i = 0; i < 3000; i++) many.push(new Order(String((i * 7919) % 3000).padStart(4, "0")));
  calls = 0;
  many.sort();
  if (many[0].id !== "0000" || many[2999].id !== "2999" || calls !== 3000) return 9;
  return 0;
}
