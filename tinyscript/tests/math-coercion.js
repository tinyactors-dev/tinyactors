class Refused extends Error {}

/* No bracket anywhere: naming Math.max, min or hypot, or calling Number, is enough for an object argument to convert on a
 * guest frame. */
export function main() {
  let order = "";
  const number = (name, value) => ({ valueOf() { order += name; return value; } });
  if (Math.max(1, number("a", 3)) !== 3 || order !== "a") return 1;
  order = "";
  if (!Number.isNaN(Math.max(NaN, number("a", 3), number("b", 4))) || order !== "ab") return 2;
  order = "";
  if (Math.min(number("a", 5), 2, number("b", "1")) !== 1 || order !== "ab") return 3;
  order = "";
  if (Math.hypot(number("a", 3), number("b", 4)) !== 5 || order !== "ab") return 4;
  order = "";
  if (Math.hypot(Infinity, number("a", NaN)) !== Infinity || order !== "a") return 5;
  const larger = Math.max;
  order = "";
  if (larger(number("a", -1), -2) !== -1 || order !== "a") return 6;
  if (!Object.is(Math.min(0, number("a", -0)), -0) || !Object.is(Math.max(-0, number("b", 0)), 0)) return 7;
  order = "";
  if (Math.max(number("a", 1), { valueOf() { return {}; }, toString() { order += "t"; return "9"; } }) !== 9 ||
      order !== "at") return 8;
  order = "";
  try {
    Math.hypot(number("a", 1), { valueOf() { throw new Refused(); } }, number("c", 2));
    return 9;
  } catch (error) {
    if (!(error instanceof Refused) || order !== "a") return 10;
  }
  try {
    Math.min({ valueOf: undefined, toString: undefined });
    return 11;
  } catch (error) {
    if (!(error instanceof TypeError)) return 12;
  }
  order = "";
  if (Number(number("a", "7")) !== 7 || order !== "a") return 14;
  if (Math.max(1, 5, 3) !== 5 || Math.min() !== Infinity || Math.hypot() !== 0) return 13;
  // The other Math functions, atob and btoa replay a guest conversion, each argument once, in order.
  order = "";
  if (Math.floor(number("a", 2.5)) !== 2 || Math.pow(number("b", 2), number("c", 3)) !== 8 ||
      Math.atan2(number("d", 0), number("e", 1)) !== 0 || Math.imul(number("f", 3), 4) !== 12 || order !== "abcdef") return 15;
  try {
    Math.pow(number("g", 2), { valueOf() { throw new Refused(); } });
    return 16;
  } catch (error) {
    if (!(error instanceof Refused) || order !== "abcdefg") return 17;
  }
  const encoded = { toString() { order += "h"; return "aGk="; } };
  if (atob(encoded) !== "hi" || btoa({ toString() { return "hi"; } }) !== "aGk=" || order !== "abcdefgh") return 18;
  return 0;
}
