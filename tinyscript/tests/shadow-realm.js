// ShadowRealm as a storefront uses it: a merchant's pricing rule runs in a realm of its own, so its
// globals and built-ins stay apart from the checkout's. Only primitives and functions cross the
// boundary, each function wrapped, and an error in the rule reaches the checkout as its own
// TypeError. Returns 0, or the number of the first check that failed.
export function main() {
  const rules = new ShadowRealm();
  if (Object.prototype.toString.call(rules) !== "[object ShadowRealm]" || !(rules instanceof ShadowRealm)) return 1;

  // The source's completion value is the result; a primitive crosses as it is.
  if (rules.evaluate("1 + 1") !== 2 || rules.evaluate("") !== undefined || rules.evaluate("'EUR'") !== "EUR") return 2;

  // The realm's globals and built-ins are its own. The source is a Script: its vars and functions are
  // the realm's globals, its let, const and class the evaluation's own.
  rules.evaluate("var currency = 'EUR'; function rate() { return 0.25; } globalThis.taxRate = rate();");
  if (globalThis.currency !== undefined || rules.evaluate("taxRate") !== 0.25 || rules.evaluate("currency") !== "EUR") return 3;
  if (rules.evaluate("Object.getPrototypeOf([]) === Array.prototype && typeof checkout === 'undefined'") !== true) return 4;

  // A function crosses as a WrappedFunction of the caller's realm, with its target's name and length.
  const price = rules.evaluate("(function price(cents, quantity) { return cents * quantity * (1 + taxRate); })");
  if (typeof price !== "function" || price.name !== "price" || price.length !== 2) return 5;
  if (Object.getPrototypeOf(price) !== Function.prototype || price(400, 2) !== 1000) return 6;

  // A function argument is wrapped into the other realm; an object is refused either way.
  const discounted = rules.evaluate("(discount, cents) => discount(cents) - 1");
  if (discounted((cents) => cents / 2, 1000) !== 499) return 7;
  try { discounted({ percent: 10 }, 1000); return 8; } catch (e) { if (e.constructor !== TypeError) return 9; }
  try { rules.evaluate("({ total: 1 })"); return 10; } catch (e) { if (e.constructor !== TypeError) return 11; }
  const failing = rules.evaluate("() => { throw new RangeError('no rule for this region'); }");
  try { failing(); return 12; } catch (e) { if (e.constructor !== TypeError) return 13; }

  // A throw in the realm is a TypeError of the caller's realm; a source that does not compile a SyntaxError.
  try { rules.evaluate("throw new RangeError('no rule')"); return 14; } catch (e) { if (e.constructor !== TypeError) return 15; }
  try { rules.evaluate("let ="); return 16; } catch (e) { if (e.constructor !== SyntaxError) return 17; }

  // Each evaluation wraps anew, and wrappers share no properties with their target.
  rules.evaluate("globalThis.rule = function rule() { return 'flat'; }");
  const first = rules.evaluate("rule"), second = rules.evaluate("rule");
  first.region = "EU";
  if (first === second || first() !== "flat" || rules.evaluate("rule.region") !== undefined) return 18;

  // The refusals: a call without new, another receiver, a source that is no string.
  try { ShadowRealm(); return 19; } catch (e) { if (e.constructor !== TypeError) return 20; }
  try { ShadowRealm.prototype.evaluate.call({}, "1"); return 21; } catch (e) { if (e.constructor !== TypeError) return 22; }
  try { rules.evaluate(1); return 23; } catch (e) { if (e.constructor !== TypeError) return 24; }

  // A const of one evaluation is not the next one's, which may declare it again; a function made in
  // the first keeps reading the first's, after it ended.
  const counter = rules.evaluate("let orders = 10; const next = () => ++orders; next");
  if (rules.evaluate("const next = 1; typeof orders") !== "undefined" || counter() !== 11 || counter() !== 12) return 25;
  // A let and a var or a function of one name is a SyntaxError, as in any Script.
  try { rules.evaluate("let sku; var sku;"); return 26; } catch (e) { if (e.constructor !== SyntaxError) return 27; }
  // A BigInt literal compiles at run time too.
  if (rules.evaluate("String(2n ** 70n)") !== "1180591620717411303424") return 28;
  return 0;
}
