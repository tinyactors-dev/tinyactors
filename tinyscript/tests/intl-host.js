// Locale data from the host (intl.localeData): run with --locale-data tests/intl-data, which holds
// de, fr and ja from CLDR 48 (tools/intl-locale-data.mjs), and ar-EG's default numbering system
// alone; without it every locale formats as "en".
// Prints each result and its resolved locale. The expected strings are ICU's (Node 26, CLDR 48),
// but for ja's date range: CLDR's interval format ("2026年1月4日～9日"), where ICU writes
// "2026/01/04～2026/01/09".
export function main() {
  // A locale and an option the program converts, before any other request: each converted once,
  // the call replayed across the host's request for de-AT (d-native-coercion-replay).
  const conversions = [];
  const austrian = { toString() { conversions.push("toString"); return "de-AT"; } };
  const digits = { valueOf() { conversions.push("valueOf"); return 2; } };
  const converted = new Intl.NumberFormat([austrian], { minimumFractionDigits: digits });
  console.log(JSON.stringify(converted.format(1)), converted.resolvedOptions().locale, conversions.join());
  const cases = [
    ["de-DE", {}, 1234.5], ["de-DE", { style: "currency", currency: "EUR" }, -1234.5], ["fr", { style: "percent" }, 0.5],
    ["fr-CA", {}, 1234567.5], ["ja-JP", { style: "currency", currency: "JPY" }, 1234], ["de", { notation: "compact" }, 1234567],
    ["de", { notation: "compact" }, 98765], ["ja", { notation: "compact" }, 9876], ["ar-EG", {}, 1234.5],
    [["xx", "de"], {}, 0.5],
  ];
  for (const [locales, options, value] of cases) {
    const format = new Intl.NumberFormat(locales, options);
    console.log(JSON.stringify(format.format(value)), format.resolvedOptions().locale);
  }
  console.log(Intl.NumberFormat.supportedLocalesOf(["de-AT", "xx", "en-US", "ja"]).join());
  // A compact plural reads the whole value and its exponent: 1.5 M is fr's "many", like 1 M.
  const compact = new Intl.PluralRules("fr", { notation: "compact" });
  console.log(compact.select(1e6), compact.select(1.5e6), compact.select(1500), new Intl.PluralRules("fr").select(1.5e6));
  for (const [locale, unit, unitDisplay, value] of [["de", "kilometer-per-hour", "long", 5], ["fr", "liter", "short", 2.5], ["ja", "celsius", "narrow", 21]])
    console.log(JSON.stringify(new Intl.NumberFormat(locale, { style: "unit", unit, unitDisplay }).format(value)));
  for (const locale of ["de-DE", "fr", "ja"]) {
    const cardinal = new Intl.PluralRules(locale), ordinal = new Intl.PluralRules(locale, { type: "ordinal" });
    const categories = [0, 1, 2, 1.5, 1000000].map((value) => cardinal.select(value)).join();
    const resolved = cardinal.resolvedOptions();
    console.log(categories, ordinal.select(1), cardinal.selectRange(1, 2), resolved.pluralCategories.join(), resolved.locale);
  }
  const date = new Date(Date.UTC(2026, 0, 4, 15, 5)), next = new Date(Date.UTC(2026, 0, 9, 15, 5));
  for (const locale of ["de-DE", "fr", "ja"]) {
    const full = new Intl.DateTimeFormat(locale, { timeZone: "UTC", dateStyle: "full", timeStyle: "short" });
    const parts = new Intl.DateTimeFormat(locale, { timeZone: "UTC", month: "short", day: "numeric", hour: "numeric", minute: "2-digit" });
    const range = new Intl.DateTimeFormat(locale, { timeZone: "UTC", dateStyle: "long" });
    console.log(JSON.stringify(full.format(date)), JSON.stringify(parts.format(date)), JSON.stringify(range.formatRange(date, next)), full.resolvedOptions().hourCycle);
  }
  for (const locale of ["de-DE", "fr", "ja"])
    console.log(new Intl.ListFormat(locale).format(["a", "b", "c"]), new Intl.ListFormat(locale, { type: "disjunction" }).format(["a", "b"]));
  for (const locale of ["de-DE", "fr", "ja"]) {
    const relative = new Intl.RelativeTimeFormat(locale, { numeric: "auto" });
    console.log(relative.format(-1, "day"), "|", relative.format(3, "hours"), "|", relative.format(-1234.5, "month"));
  }
  for (const locale of ["de-DE", "fr", "ja"]) {
    const name = (type, code) => new Intl.DisplayNames(locale, { type }).of(code);
    console.log(name("language", "en-GB"), "|", name("language", "zh-Hant-TW"), "|", name("region", "US"), "|", name("currency", "EUR"),
      "|", name("dateTimeField", "weekday"));
  }
  for (const locale of ["de-DE", "fr", "ja"]) {
    const duration = { hours: 1, minutes: 2, seconds: 3, milliseconds: 450 };
    console.log(new Intl.DurationFormat(locale, { style: "long" }).format(duration), "|", new Intl.DurationFormat(locale, { style: "digital" }).format(duration));
  }
  for (const locale of ["de-DE", "fr", "ja"]) {
    const words = new Intl.Segmenter(locale, { granularity: "word" });
    console.log(words.resolvedOptions().locale, "|", Array.from(words.segment("Grüß Gott, l'été!"), (s) => s.segment).join("/"));
  }
  return 0;
}
