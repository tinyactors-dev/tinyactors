// The locale-sensitive methods of other built-ins over Intl (ECMA-402 19 to 21): localeCompare,
// Number's, BigInt's and Date's toLocaleString methods and toLocaleLowerCase and toLocaleUpperCase. Run as
// is, every locale formats as "en"; with --locale-data tests/intl-data, de, fr and ja come from the
// host. The expected strings are ICU's (Node 26, CLDR 48, time zone UTC).
const date = new Date(Date.UTC(2026, 0, 4, 4, 5, 6));
const results = [
  () => date.toLocaleString(), () => date.toLocaleDateString(), () => date.toLocaleTimeString(),
  () => date.toLocaleString("en", { month: "long" }), () => date.toLocaleDateString("en", { hour: "numeric" }),
  () => date.toLocaleTimeString("en", { weekday: "long" }), () => date.toLocaleDateString("en", { dateStyle: "full" }),
  () => new Date(NaN).toLocaleString(), () => (1234567.891).toLocaleString(),
  () => (1234.5).toLocaleString("en", { style: "currency", currency: "EUR" }), () => (0.256).toLocaleString(undefined, { style: "percent" }),
  () => ["b", "a", "B", "ä", "a10", "a2"].sort((x, y) => x.localeCompare(y)).join(),
  () => "a10".localeCompare("a2", undefined, { numeric: true }), () => "ä".localeCompare("a", "en", { sensitivity: "base" }),
  () => "Iİıi".toLocaleLowerCase("tr"), () => "Iİıi".toLocaleUpperCase("az"), () => "Iİıi".toLocaleUpperCase("en-US"),
  () => (1234567.891).toLocaleString("de-DE"), () => date.toLocaleString("fr"), () => date.toLocaleDateString("ja", { dateStyle: "long" }),
  () => date.toLocaleDateString("en", { timeStyle: "short" }), () => date.toLocaleTimeString("en", { dateStyle: "short" }),
  () => "a".toLocaleLowerCase("x-"), () => Date.prototype.toLocaleString.call({}), () => String.prototype.localeCompare.call(null, "a"),
  () => 12345678901234567890n.toLocaleString(), () => (-1234n).toLocaleString("de-DE", { style: "currency", currency: "EUR" }),
  () => BigInt.prototype.toLocaleString.call(1), () => "I\u0323\u0307 I\u0307 \u0130".toLocaleLowerCase("tr"),
  () => "I\u0300 \u00cc J\u0301".toLocaleLowerCase("lt"), () => "i\u0307 j\u0323\u0307 \u{1d422}\u0307".toLocaleUpperCase("lt"),
];

export function main() {
  for (const result of results) {
    try { console.log(JSON.stringify(result())); } catch (error) { console.log(error.constructor.name); }
  }
  return 0;
}
