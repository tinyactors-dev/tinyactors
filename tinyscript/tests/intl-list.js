// Intl.ListFormat over the built-in "en" data (ECMA-402 13): each type and style for lists of zero
// to five strings, formatToParts, iterables and resolvedOptions. Prints each result; the expected
// strings are ICU's (Node 26, CLDR 48).
export function main() {
  const out = [];
  const items = [[], ["a"], ["a", "b"], ["a", "b", "c"], ["a", "b", "c", "d", "e"]];
  for (const type of ["conjunction", "disjunction", "unit"])
    for (const style of ["long", "short", "narrow"]) {
      const format = new Intl.ListFormat("en", { type, style });
      out.push(items.map((list) => format.format(list)).join(" | "));
    }
  out.push(JSON.stringify(new Intl.ListFormat("en").formatToParts(["x", "y", "z"])));
  out.push(JSON.stringify(new Intl.ListFormat("en", { type: "unit" }).resolvedOptions()));
  out.push(new Intl.ListFormat().format(new Set(["p", "q"])), new Intl.ListFormat().format("ab"));
  out.push(Object.prototype.toString.call(new Intl.ListFormat()), Intl.ListFormat.length, Intl.ListFormat.prototype.format.length);
  for (const run of [() => Intl.ListFormat(), () => new Intl.ListFormat("en", { type: "x" }), () => new Intl.ListFormat("en", null),
    () => new Intl.ListFormat().format([1]), () => new Intl.ListFormat().format(5)])
    try { run(); out.push("no error"); } catch (error) { out.push(error.constructor.name); }
  console.log(out.join("\n"));
  return 0;
}
