// Locale data from the host (intl.localeData): run with --locale-data tests/intl-data, which holds
// de, fr and ja from CLDR 48 (tools/intl-locale-data.mjs); without it every locale formats as "en".
// Prints each result and its resolved locale. The expected strings are ICU's (Node 26, CLDR 48).
export function main() {
  const cases = [
    ["de-DE", {}, 1234.5], ["de-DE", { style: "currency", currency: "EUR" }, -1234.5], ["fr", { style: "percent" }, 0.5],
    ["fr-CA", {}, 1234567.5], ["ja-JP", { style: "currency", currency: "JPY" }, 1234], ["de", { notation: "compact" }, 1234567],
    [["xx", "de"], {}, 0.5],
  ];
  for (const [locales, options, value] of cases) {
    const format = new Intl.NumberFormat(locales, options);
    console.log(JSON.stringify(format.format(value)), format.resolvedOptions().locale);
  }
  console.log(Intl.NumberFormat.supportedLocalesOf(["de-AT", "xx", "en-US", "ja"]).join());
  return 0;
}
