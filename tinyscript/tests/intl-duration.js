// Intl.DurationFormat over the built-in "en" data (ECMA-402 DurationFormat): every style, the digital
// units with their fractions, signs, the unit styles and displays, invalid durations and options,
// formatToParts and resolvedOptions. Prints each result; the expected strings are ICU's (Node 26,
// CLDR 48), but for a String duration ("P1Y"): a RangeError, as ToDurationRecord says, where V8 reads
// it as a Temporal.Duration.
export function main() {
  const d = {years: 1, months: 2, weeks: 3, days: 4, hours: 5, minutes: 6, seconds: 7, milliseconds: 8, microseconds: 9, nanoseconds: 10};
  const t = (o, x) => { try { return JSON.stringify(new Intl.DurationFormat("en", o).format(x)); } catch (e) { return e.constructor.name; } };
  const out = [];
  for (const style of ["long", "short", "narrow", "digital"]) {
    out.push(style + " " + t({style}, d));
    out.push(style + " " + t({style}, {hours: 1, minutes: 2, seconds: 3}));
    out.push(style + " " + t({style}, {hours: -1, minutes: -2, seconds: -3, milliseconds: -450}));
    out.push(style + " " + t({style}, {days: 2, seconds: 5}));
    out.push(style + " " + t({style}, {minutes: 0}));
    out.push(style + " " + t({style}, {years: 1234567, days: -0}));
  }
  out.push(t({style: "digital", fractionalDigits: 2}, {hours: 1, minutes: 2, seconds: 3, milliseconds: 456}));
  out.push(t({hours: "numeric"}, {hours: 1, minutes: 2, seconds: 3}));
  out.push(t({hours: "2-digit", minutes: "numeric"}, {hours: 1, minutes: 2}));
  out.push(t({minutes: "numeric"}, {hours: 1, minutes: 2, seconds: 3}));
  out.push(t({style: "long", hoursDisplay: "always"}, {days: 1}));
  out.push(t({milliseconds: "numeric"}, {seconds: 1, milliseconds: 5}));
  out.push(t({microseconds: "numeric"}, {milliseconds: 1, microseconds: 5, nanoseconds: 7}));
  out.push(t({style: "digital"}, {seconds: 0, milliseconds: 0, nanoseconds: 1}));
  out.push(t({style: "digital", hoursDisplay: "auto"}, {minutes: 5, seconds: 1}));
  out.push(t({}, {years: 1.5}), t({}, {}), t({}, {years: 1, months: -1}), t({}, 5), t({}, "P1Y"), t({}, {years: 2 ** 32}));
  out.push(JSON.stringify(new Intl.DurationFormat("en").resolvedOptions()));
  out.push(JSON.stringify(new Intl.DurationFormat("en", {style: "digital", fractionalDigits: 3}).resolvedOptions()));
  out.push(JSON.stringify(new Intl.DurationFormat("en").formatToParts({hours: 1, minutes: 30})));
  out.push(JSON.stringify(new Intl.DurationFormat("en", {style: "digital"}).formatToParts({hours: 1, minutes: 30, seconds: 5})));
  out.push(Object.prototype.toString.call(new Intl.DurationFormat()), Intl.DurationFormat.length, Intl.DurationFormat.prototype.format.length);
  for (const o of [{style: "x"}, {seconds: "long", milliseconds: "numeric", microseconds: "long"}, {hours: "numeric", minutes: "long"}, {millisecondsDisplay: "always", milliseconds: "numeric", seconds: "numeric"}, {fractionalDigits: 10}])
    out.push(t(o, {hours: 1}));
  // -0 is 0; seconds summed exactly, 2^53 being out of range (4503599627370495e6 is 4503599627370494951424;
  // V8 rounds it and overflows).
  out.push(JSON.stringify(new Intl.DurationFormat("en", {yearsDisplay: "always"}).format({years: -0})));
  out.push(new Intl.DurationFormat("en", {style: "digital"}).format({milliseconds: 4503599627370497_000, microseconds: 4503599627370495_000000}));
  out.push(t({}, {seconds: 9007199254740991, milliseconds: 999, microseconds: 999, nanoseconds: 1000}));
  console.log(out.join("\n"));
  return 0;
}
