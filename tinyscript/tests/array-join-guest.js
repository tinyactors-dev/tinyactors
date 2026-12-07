// join and toString over elements whose ToString is the program's: each converts once, in order,
// with the separator converted first; an array that holds itself joins as "" there.
export function main() {
  const log = [];
  class Money {
    constructor(cents) { this.cents = cents; }
    toString() { log.push(this.cents); return "$" + (this.cents / 100).toFixed(2); }
  }
  const lines = [new Money(1250), null, new Money(99), undefined, 3];
  const separator = { toString() { log.push("sep"); return " | "; } };
  if (lines.join(separator) !== "$12.50 |  | $0.99 |  | 3") return 1;
  if (log.join() !== "sep,1250,99") return 2;
  if (String(lines) !== "$12.50,,$0.99,,3" || `${[[new Money(5)], 6]}` !== "$0.05,6" || "" + [new Money(7)] !== "$0.07") return 3;

  // An array-like invoice reads its length getter, then the separator, then each line, once each.
  const steps = [];
  const invoice = { get length() { steps.push("length"); return 2; }, get 0() { steps.push("0"); return "tea"; }, 1: new Money(300) };
  log.length = 0;
  if (Array.prototype.join.call(invoice, separator) !== "tea | $3.00" || steps.join() !== "length,0" || log.join() !== "sep,300") return 11;

  // A toString that throws stops the join; a Symbol element is a TypeError.
  let thrown = "";
  try { [new Money(1), { toString() { throw new Error("declined"); } }, new Money(2)].join(); } catch (e) { thrown = e.message; }
  if (thrown !== "declined" || log.at(-1) !== 1) return 4;
  try { [new Money(3), Symbol("sku")].join(); return 5; } catch (e) { if (!(e instanceof TypeError)) return 6; }

  // toString calls the receiver's join, or Object.prototype.toString when it is not callable.
  const statement = { id: 42, join() { return "statement-" + this.id; } };
  if (Array.prototype.toString.call(statement) !== "statement-42") return 7;
  if (Array.prototype.toString.call({ join: "no" }) !== "[object Object]") return 8;
  if (Array.prototype.toString.call(new Proxy([1, 2], {})) !== "1,2") return 9;

  // An order that lists itself joins as "" where it recurs.
  const order = ["sku-1"];
  order.push(order, [order]);
  if (order.join("-") !== "sku-1--") return 10;
  return 0;
}
