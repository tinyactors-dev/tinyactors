// Intl's locale identifiers (ECMA-402 6.2, 9.2, 14): Intl.getCanonicalLocales and Intl.Locale, with
// CLDR's aliases and likely subtags. Returns 0, or the number of the first check that failed.
function throws(kind, run) {
  try { run(); } catch (error) { return error instanceof kind; }
  return false;
}

export function main() {
  if (Object.prototype.toString.call(Intl) !== "[object Intl]" || typeof Intl.getCanonicalLocales !== "function") return 1;
  const canonical = Intl.getCanonicalLocales(["EN-us", "en-US", "cmn-hans-cn", "sl-rozaj-biske-1994", "it-u-nu-latn-ca-gregory"]);
  if (canonical.join() !== "en-US,zh-Hans-CN,sl-1994-biske-rozaj,it-u-ca-gregory-nu-latn") return 2;
  // Aliases: language (adding a script or a region it lacks), region (the language's likely one of
  // several), variant, sign language, and the u and t extensions' values.
  const aliases = {
    "sh": "sr-Latn", "sh-Cyrl": "sr-Cyrl", "cnr-BA": "sr-BA", "iw": "he", "aar-x-private": "aa-x-private",
    "ru-SU": "ru-RU", "hy-SU": "hy-AM", "sr-Latn-CS": "sr-Latn-RS", "de-DD": "de-DE", "art-lojban": "jbo",
    "hy-arevmda": "hyw", "ja-latn-hepburn-heploc": "ja-Latn-alalc97", "sgn-GR": "gss",
    "und-u-ca-islamicc": "und-u-ca-islamic-civil", "und-u-kn-yes": "und-u-kn", "und-u-kf-yes": "und-u-kf-yes",
    "und-u-tz-eire": "und-u-tz-iedub", "en-t-iw": "en-t-he", "DE-T-M0-DIN-K0-QWERTZ": "de-t-k0-qwertz-m0-din",
    "und-Latn-t-und-hani-m0-names": "und-Latn-t-und-hani-m0-prprname", "en-a-bar-x-u-foo": "en-a-bar-x-u-foo",
  };
  for (const [tag, expected] of Object.entries(aliases)) if (Intl.getCanonicalLocales(tag)[0] !== expected) return 3;
  if (Intl.getCanonicalLocales(["de", "DE", new Intl.Locale("de")]).length !== 1 || Intl.getCanonicalLocales().length !== 0) return 4;
  for (const bad of ["", "en-", "en--US", "x-private", "en-u-c0", "de-1996-1996", "en-u-ca-gregory-u-nu-latn", "en-t", "i-klingon", "en_US", "ŝ"])
    if (!throws(RangeError, () => Intl.getCanonicalLocales(bad))) return 5;
  if (!throws(TypeError, () => Intl.getCanonicalLocales([1])) || !throws(TypeError, () => Intl.getCanonicalLocales(null))) return 6;

  const locale = new Intl.Locale("en-Latn-US-u-ca-gregory", { numeric: true, hourCycle: "h23", region: "GB" });
  if (locale.toString() !== "en-Latn-GB-u-ca-gregory-hc-h23-kn" || locale.baseName !== "en-Latn-GB") return 7;
  if (locale.language !== "en" || locale.script !== "Latn" || locale.region !== "GB" || locale.calendar !== "gregory") return 8;
  if (locale.numeric !== true || locale.hourCycle !== "h23" || locale.collation !== undefined || locale.variants !== undefined) return 9;
  if (new Intl.Locale("de", { firstDayOfWeek: "1" }).firstDayOfWeek !== "mon" || new Intl.Locale("sl-rozaj-biske").variants !== "biske-rozaj") return 10;
  if (!(locale instanceof Intl.Locale) || Intl.Locale.length !== 1 || Intl.Locale.name !== "Locale") return 11;
  const baseName = Object.getOwnPropertyDescriptor(Intl.Locale.prototype, "baseName");
  if (baseName.get.name !== "get baseName" || baseName.enumerable || Intl.Locale.prototype[Symbol.toStringTag] !== "Intl.Locale") return 12;
  if (!throws(TypeError, () => Intl.Locale("en")) || !throws(TypeError, () => new Intl.Locale(5)) || !throws(RangeError, () => new Intl.Locale("en", { hourCycle: "h25" }))) return 13;
  if (!throws(RangeError, () => new Intl.Locale("en", { script: "La" })) || !throws(TypeError, () => baseName.get.call({}))) return 14;

  // Likely subtags (UTS 35, 4.4).
  const maximal = { "en": "en-Latn-US", "en-Shaw": "en-Shaw-GB", "und": "en-Latn-US", "und-Thai": "th-Thai-TH", "und-419": "es-Latn-419",
    "und-Cyrl-RO": "bg-Cyrl-RO", "und-AQ": "en-Latn-AQ", "zh-TW": "zh-Hant-TW", "sr-ME": "sr-Latn-ME", "it-Kana-CA": "it-Kana-CA",
    "de-u-co-phonebk": "de-Latn-DE-u-co-phonebk" };
  for (const [tag, expected] of Object.entries(maximal)) if (new Intl.Locale(tag).maximize().toString() !== expected) return 15;
  const minimal = { "en-Latn-US": "en", "en-Latn-GB": "en-GB", "zh-Hant-TW": "zh-TW", "de-Latn-AT": "de-AT", "und-Latn-AQ": "en-AQ", "en-Arab-US": "en-Arab" };
  for (const [tag, expected] of Object.entries(minimal)) if (new Intl.Locale(tag).minimize().toString() !== expected) return 16;
  if (!(new Intl.Locale("en").maximize() instanceof Intl.Locale)) return 17;
  if (Intl.supportedValuesOf("calendar").indexOf("gregory") < 0 || !throws(RangeError, () => Intl.supportedValuesOf("nope"))) return 18;
  // A language whose variant CLDR replaces with another language.
  if (Intl.getCanonicalLocales(["cel-gaulish", "zh-guoyu", "art-lojban", "zh-hakka-fonipa"]).join() !== "xtg,zh,jbo,hak-fonipa") return 19;
  if (new Intl.Locale("cel-gaulish", { language: "fr", region: "FR" }).toString() !== "fr-FR") return 20;
  if (Intl.supportedValuesOf("numberingSystem").length !== 78 || Intl.supportedValuesOf("numberingSystem")[0] !== "adlm") return 21;
  // Locale info: CLDR's numbering systems (the default, then the native one), calendars, collations,
  // hour cycles, text direction, time zones and week data, all compiled in.
  const info = (tag) => new Intl.Locale(tag);
  if (info("ar").getNumberingSystems().join() !== "latn,arab" || info("ar-SA").getNumberingSystems().join() !== "arab" ||
      info("en-u-nu-thai").getNumberingSystems().join() !== "thai") return 22;
  if (info("ja-JP").getCalendars().join() !== "gregory,japanese" || info("de").getCollations().join() !== "emoji,eor,phonebk" ||
      info("en-US").getHourCycles().join() !== "h12" || info("en-GB").getHourCycles().join() !== "h23") return 23;
  if (info("he").getTextInfo().direction !== "rtl" || info("en-US").getTimeZones().length !== 29 || info("en-US").getTimeZones()[0] !== "America/Adak")
    return 24;
  const us = info("en-US").getWeekInfo(), de = info("de-DE").getWeekInfo();
  if (us.firstDay !== 7 || us.weekend.join() !== "6,7" || de.firstDay !== 1) return 25;
  return 0;
}
