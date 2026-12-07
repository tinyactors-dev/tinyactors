// Intl.DisplayNames over the built-in "en" data (ECMA-402 12): languages in the dialect and standard
// displays, regions, scripts, currencies, calendars and date fields in each style, the fallbacks and
// resolvedOptions. Prints each result; the expected strings are ICU's (Node 26, CLDR 48).
export function main() {
  const D = (o) => new Intl.DisplayNames("en", o);
  const t = (o, c) => { try { return JSON.stringify(D(o).of(c)); } catch (e) { return e.constructor.name; } };
  const out = [];
  for (const c of ["en", "en-US", "en-GB", "en-Latn-US", "zh-Hant-TW", "zh-Hant", "sr-Latn", "xyz", "xyz-US", "de-CH", "de-AT-1996", "es-419", "en-u-ca-gregory", "nds-NL", "az", "az-Latn", "fr-CA", "pt-BR", "en-ZZ", "root", "ZH-hant", "iw", "sh", "en-x-foo", "a"])
    out.push([c, t({type: "language"}, c), t({type: "language", languageDisplay: "standard"}, c), t({type: "language", style: "short"}, c), t({type: "language", fallback: "none"}, c)].join(" "));
  for (const c of ["US", "419", "001", "ZZ", "XK", "CD", "AA", "1234", "HK"])
    out.push([c, t({type: "region"}, c), t({type: "region", style: "short"}, c), t({type: "region", style: "narrow"}, c), t({type: "region", fallback: "none"}, c)].join(" "));
  for (const c of ["Latn", "Zzzz", "Abcd", "Arab"]) out.push([c, t({type: "script"}, c), t({type: "script", style: "short"}, c), t({type: "script", fallback: "none"}, c)].join(" "));
  for (const c of ["USD", "eur", "XYZ", "JPY", "CNY"]) out.push([c, t({type: "currency"}, c), t({type: "currency", style: "short"}, c), t({type: "currency", fallback: "none"}, c)].join(" "));
  for (const c of ["gregory", "islamic-civil", "roc", "japanese", "xxx", "ethioaa", "iso8601", "x"]) out.push([c, t({type: "calendar"}, c), t({type: "calendar", fallback: "none"}, c)].join(" "));
  for (const c of ["era", "year", "quarter", "month", "weekOfYear", "weekday", "day", "dayPeriod", "hour", "minute", "second", "timeZoneName", "week"])
    out.push([c, t({type: "dateTimeField"}, c), t({type: "dateTimeField", style: "short"}, c), t({type: "dateTimeField", style: "narrow"}, c)].join(" "));
  out.push(JSON.stringify(D({type: "language"}).resolvedOptions()), JSON.stringify(D({type: "region", style: "short", fallback: "none"}).resolvedOptions()));
  out.push(Object.prototype.toString.call(D({type: "script"})), Intl.DisplayNames.length, Intl.DisplayNames.prototype.of.length);
  for (const f of [() => Intl.DisplayNames("en", {type: "region"}), () => new Intl.DisplayNames("en"), () => new Intl.DisplayNames("en", {}), () => new Intl.DisplayNames("en", {type: "x"}), () => new Intl.DisplayNames("en", "region")])
    try { f(); out.push("no error"); } catch (e) { out.push(e.constructor.name); }
  console.log(out.join("\n"));
  return 0;
}
