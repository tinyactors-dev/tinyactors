// Intl.RelativeTimeFormat over the built-in "en" data (ECMA-402 18): every style, numeric and unit for
// nearby, negative, fractional and large values, formatToParts and resolvedOptions. Prints each
// result; the expected strings are ICU's (Node 26, CLDR 48).
export function main() {
  const out = [];
  const values = [-2, -1, -0, 0, 1, 2, 3, -3.5, 1000, 1234567.891];
  for (const style of ["long", "short", "narrow"])
    for (const numeric of ["always", "auto"]) {
      const f = new Intl.RelativeTimeFormat("en", {style, numeric});
      for (const unit of ["second", "minutes", "hour", "day", "weeks", "month", "quarter", "year"])
        out.push(values.map((v) => f.format(v, unit)).join(" | "));
    }
  out.push(JSON.stringify(new Intl.RelativeTimeFormat("en").formatToParts(-1234.5, "day")));
  out.push(JSON.stringify(new Intl.RelativeTimeFormat("en", {numeric: "auto"}).formatToParts(1, "day")));
  out.push(JSON.stringify(new Intl.RelativeTimeFormat("en", {numeric: "auto"}).formatToParts(5, "day")));
  out.push(JSON.stringify(new Intl.RelativeTimeFormat("en", {style: "narrow"}).resolvedOptions()));
  out.push(Object.prototype.toString.call(new Intl.RelativeTimeFormat()), Intl.RelativeTimeFormat.length, Intl.RelativeTimeFormat.prototype.format.length);
  for (const f of [() => Intl.RelativeTimeFormat(), () => new Intl.RelativeTimeFormat("en", {style: "x"}), () => new Intl.RelativeTimeFormat().format(1, "decade"),
    () => new Intl.RelativeTimeFormat().format(Infinity, "day"), () => new Intl.RelativeTimeFormat().format(NaN, "days"), () => new Intl.RelativeTimeFormat("en", {numberingSystem: "x"})])
    try { f(); out.push("no error"); } catch (e) { out.push(e.constructor.name); }
  console.log(out.join("\n"));
  return 0;
}
