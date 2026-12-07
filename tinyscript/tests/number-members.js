class Refused extends Error {}

export function main() {
  const local = Number.prototype.toLocaleString;
  if (typeof local !== "function" || local.length !== 0 || local.name !== "toLocaleString" ||
      !Object.prototype.hasOwnProperty.call(Number.prototype, "toLocaleString")) return 1;
  if ((1234.5).toLocaleString() !== "1,234.5" || local.call(new Number(-0)) !== "-0" ||
      (255).toLocaleString(16) !== "255") return 2;
  try {
    local.call("1");
    return 3;
  } catch (error) {
    if (!(error instanceof TypeError)) return 4;
  }
  let calls = 0;
  const three = { valueOf() { calls++; return "3"; }, toString() { return "7"; } };
  if (Number(three) !== 3 || calls !== 1) return 5;
  if (Number({ valueOf() { return {}; }, toString() { return "12"; } }) !== 12) return 6;
  if (Number({ [Symbol.toPrimitive](hint) { return hint === "number" ? 42 : 0; } }) !== 42) return 7;
  if (Number(new Number(8)) !== 8 || !Number.isNaN(Number([2, 4])) || Number([5]) !== 5) return 8;
  try {
    Number({ valueOf() { throw new Refused(); } });
    return 9;
  } catch (error) {
    if (!(error instanceof Refused)) return 10;
  }
  try {
    Number({ valueOf: undefined, toString: undefined });
    return 11;
  } catch (error) {
    if (!(error instanceof TypeError)) return 12;
  }
  calls = 0;
  const two = { valueOf() { calls++; return 2; } };
  if ((1.005).toFixed(two) !== "1.00" || (123.456).toPrecision(two) !== "1.2e+2" ||
      (0.5).toExponential(two) !== "5.00e-1" || calls !== 3) return 13;
  calls = 0;
  const infinite = { valueOf() { calls++; return Infinity; } };
  if (NaN.toPrecision(infinite) !== "NaN" || new Number(NaN).toPrecision(infinite) !== "NaN" || calls !== 2) return 14;
  try {
    (1).toExponential({ valueOf() { throw new Refused(); } });
    return 15;
  } catch (error) {
    if (!(error instanceof Refused)) return 16;
  }
  calls = 0;
  try {
    Number.prototype.toFixed.call("1", two);
    return 17;
  } catch (error) {
    if (!(error instanceof TypeError) || calls !== 0) return 18;
  }
  try {
    (1).toFixed({ valueOf: undefined, toString: undefined });
    return 19;
  } catch (error) {
    if (!(error instanceof TypeError)) return 20;
  }
  return 0;
}
