// structuredClone (the HTML standard's structured clone). Returns 0, or the number of the first check
// that failed.
function refused(value) {
  try { structuredClone(value); } catch (error) {
    return error instanceof DOMException && error.name === "DataCloneError" && error.code === 25;
  }
  return false;
}

export function main() {
  if (structuredClone(1.5) !== 1.5 || structuredClone("text") !== "text" || structuredClone(null) !== null) return 1;
  if (structuredClone(undefined) !== undefined || structuredClone(10n) !== 10n || structuredClone(true) !== true) return 2;
  // An order and its lines: a new object graph, the same shape, nothing shared with the source.
  const customer = { id: "c-7", name: "Ann" };
  const order = { id: 41, customer, lines: [{ sku: "tea", qty: 2 }, { sku: "mug", qty: 1 }], billing: customer, note: undefined };
  const copy = structuredClone(order);
  if (copy === order || copy.lines === order.lines || copy.customer === customer) return 3;
  if (copy.customer !== copy.billing || copy.lines[1].sku !== "mug" || !("note" in copy)) return 4;
  if (JSON.stringify(copy) !== JSON.stringify(order)) return 5;
  // A cycle comes out as a cycle.
  const session = { state: "open" };
  session.self = session;
  const again = structuredClone(session);
  if (again.self !== again || again === session) return 6;
  // Arrays keep their length, holes and own enumerable properties.
  const sparse = [1, , 3];
  sparse.label = "draft";
  const array = structuredClone(sparse);
  if (array.length !== 3 || 1 in array || array[2] !== 3 || array.label !== "draft" || !Array.isArray(array)) return 7;
  // A class instance becomes an ordinary object; non-enumerable and symbol-keyed properties are left out.
  class Payment { constructor() { this.amount = 12; } total() { return this.amount; } }
  const payment = new Payment();
  Object.defineProperty(payment, "secret", { value: 1, enumerable: false });
  payment[Symbol("tag")] = 2;
  const plain = structuredClone(payment);
  if (Object.getPrototypeOf(plain) !== Object.prototype || plain.amount !== 12 || "secret" in plain) return 8;
  if (Object.getOwnPropertySymbols(plain).length !== 0) return 9;
  // Dates, RegExps and wrappers are new objects of their kind.
  const placed = new Date(Date.UTC(2026, 11, 7));
  const date = structuredClone(placed);
  if (!(date instanceof Date) || date === placed || date.getTime() !== placed.getTime()) return 10;
  const pattern = /ord-(\d+)/gi;
  pattern.lastIndex = 4;
  const regexp = structuredClone(pattern);
  if (!(regexp instanceof RegExp) || regexp.source !== "ord-(\\d+)" || regexp.flags !== "gi" || regexp.lastIndex !== 0) return 11;
  const wrapped = structuredClone([new Number(3), new String("ab"), new Boolean(false), Object(5n)]);
  if (!(wrapped[0] instanceof Number) || wrapped[0].valueOf() !== 3 || wrapped[1].valueOf() !== "ab") return 12;
  if (wrapped[2].valueOf() !== false || typeof wrapped[3] !== "object" || wrapped[3].valueOf() !== 5n) return 13;
  // Maps and Sets: their entries cloned, references into the rest of the graph kept.
  const pending = new Map([["c-7", order], ["c-8", { id: 42 }]]);
  const graph = structuredClone({ pending, seen: new Set([order, "c-9"]), order });
  if (!(graph.pending instanceof Map) || graph.pending.size !== 2 || graph.pending.get("c-7") !== graph.order) return 14;
  if (!(graph.seen instanceof Set) || !graph.seen.has(graph.order) || !graph.seen.has("c-9")) return 15;
  // Errors: their class by name, message and cause; DOMExceptions keep name and message.
  const failure = structuredClone(new RangeError("over the limit", { cause: { code: 7 } }));
  if (!(failure instanceof RangeError) || failure.message !== "over the limit" || failure.cause.code !== 7) return 16;
  if (Object.keys(failure).length !== 0) return 17;
  const renamed = new TypeError("bad");
  renamed.name = "PaymentError";
  if (structuredClone(renamed).constructor !== Error || structuredClone(renamed).message !== "bad") return 18;
  const aborted = structuredClone(new DOMException("cancelled", "AbortError"));
  if (!(aborted instanceof DOMException) || aborted.name !== "AbortError" || aborted.message !== "cancelled" || aborted.code !== 20) return 19;
  // What cannot be cloned is a DataCloneError.
  if (!refused(Symbol("s")) || !refused(() => 1) || !refused({ handler() {} }) || !refused(new WeakMap())) return 20;
  if (!refused(Promise.resolve(1)) || !refused({ order: new Proxy({}, {}) }) || !refused([new WeakSet()])) return 21;
  try { structuredClone(); return 22; } catch (error) { if (!(error instanceof TypeError)) return 22; }
  if (structuredClone(order, { transfer: [] }).id !== 41 || structuredClone(order, undefined).id !== 41) return 23;
  return 0;
}
