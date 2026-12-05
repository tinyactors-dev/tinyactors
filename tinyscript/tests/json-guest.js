// JSON.parse with a reviver and JSON.stringify with a replacer, a toJSON and a space, on an order: the
// guest code they call, a throw from it, and a replaced JSON.stringify that calls the original. The
// same answers whether a call is lowered to its JSON intrinsic or called generically.
// Returns 0, or the number of the first check that failed.
export function main() {
  const order = { id: "o1", total: 12.5, placed: new Date(0), items: [{ sku: "a", qty: 2 }] };
  const text = JSON.stringify(order, (key, value) => key === "qty" ? value * 10 : value, 2);
  const back = JSON.parse(text, (key, value) => key === "placed" ? "date:" + value : value);
  if (back.items[0].qty !== 20 || back.placed !== "date:1970-01-01T00:00:00.000Z" || !text.includes("\n  \"id\"")) return 1;
  let thrown = "";
  try { JSON.parse("[1,2]", () => { throw new RangeError("stop"); }); } catch (error) { thrown += error.name; }
  try { JSON.stringify({ toJSON() { throw new TypeError("no"); } }); } catch (error) { thrown += error.name; }
  if (thrown !== "RangeErrorTypeError") return 2;
  const original = JSON.stringify;
  let calls = 0;
  JSON.stringify = (value, replacer, space) => { calls += 1; return original(value, replacer, space); };
  const spied = JSON.stringify({ a: 1 }, (key, value) => typeof value === "number" ? value + 1 : value);
  JSON.stringify = original;
  if (spied !== "{\"a\":2}" || calls !== 1) return 3;
  if (JSON.stringify([undefined, () => 1], null) !== "[null,null]" || JSON.parse("1", null) !== 1 ||
      JSON.stringify({ get total() { return 3; } }) !== "{\"total\":3}") return 4;
  return 0;
}
