// Intl.DateTimeFormat with the built-in "en" data (ECMA-402 11): styles, components matched to
// CLDR's skeletons, hour cycles, UTC and offset time zones, formatToParts, formatRange and
// resolvedOptions. Each expected string is ICU's (Node 26, CLDR 48). Returns 0, or the number of
// the first check that failed.
const date = new Date(Date.UTC(2026, 0, 4, 9, 5, 7, 45)), later = new Date(Date.UTC(2026, 0, 4, 10, 30)), next = new Date(Date.UTC(2026, 0, 9, 15, 5));
const cases = [
  [{}, "1/4/2026"], [{ dateStyle: "full" }, "Sunday, January 4, 2026"], [{ dateStyle: "short" }, "1/4/26"],
  [{ timeStyle: "medium" }, "9:05:07 AM"], [{ dateStyle: "full", timeStyle: "full" }, "Sunday, January 4, 2026 at 9:05:07 AM Coordinated Universal Time"],
  [{ dateStyle: "medium", timeStyle: "short" }, "Jan 4, 2026, 9:05 AM"], [{ timeStyle: "short", hour12: false }, "09:05"],
  [{ timeStyle: "short", hourCycle: "h11" }, "9:05 AM"], [{ hour: "2-digit" }, "09 AM"], [{ hour: "2-digit", minute: "numeric" }, "09:05 AM"],
  [{ month: "2-digit", day: "numeric" }, "01/4"], [{ month: "long", year: "2-digit" }, "January 26"],
  [{ weekday: "long", month: "long", day: "numeric", year: "numeric" }, "Sunday, January 4, 2026"], [{ weekday: "long", year: "numeric" }, "2026 Sunday"],
  [{ dayPeriod: "short", hour: "numeric" }, "9 in the morning"], [{ year: "numeric", era: "long" }, "2026 Anno Domini"],
  [{ hour: "numeric", minute: "numeric", second: "numeric", fractionalSecondDigits: 3 }, "9:05:07.045 AM"], [{ hour: "numeric", hourCycle: "h24" }, "09"],
  [{ timeZoneName: "short" }, "1/4/2026, UTC"], [{ timeZone: "+05:30", timeStyle: "long" }, "2:35:07 PM GMT+5:30"],
  [{ timeZone: "-08:00", hour: "numeric", timeZoneName: "shortOffset" }, "1 AM GMT-8"], [{ timeZone: "+01:00", hour: "numeric", timeZoneName: "longOffset" }, "10 AM GMT+01:00"],
];
const ranges = [
  [{ month: "short", day: "numeric", year: "numeric" }, "Jan 4, 2026", "Jan 4\u2009–\u20099, 2026"],
  [{ dateStyle: "medium", timeStyle: "short" }, "Jan 4, 2026, 9:05\u2009–\u200910:30 AM", "Jan 4, 2026, 9:05 AM\u2009–\u2009Jan 9, 2026, 3:05 PM"],
  [{ hour: "numeric", minute: "numeric" }, "9:05\u2009–\u200910:30 AM", "1/4/2026, 9:05 AM\u2009–\u20091/9/2026, 3:05 PM"], [{}, "1/4/2026", "1/4/2026\u2009–\u20091/9/2026"],
];

function throws(kind, run) {
  try { run(); } catch (error) { return error instanceof kind; }
  return false;
}

function parts(list) { return list.map((part) => (part.source ? part.source[0] + ":" : "") + part.type + ":" + part.value).join("|"); }

export function main() {
  for (const [options, expected] of cases)
    if (new Intl.DateTimeFormat("en", { timeZone: "UTC", ...options }).format(date) !== expected) return 1;
  for (const [options, near, far] of ranges) {
    const format = new Intl.DateTimeFormat("en", { timeZone: "UTC", ...options });
    if (format.formatRange(date, later) !== near || format.formatRange(date, next) !== far) return 2;
  }
  const format = new Intl.DateTimeFormat("en", { timeZone: "UTC", dateStyle: "medium", timeStyle: "short" });
  if (parts(format.formatToParts(date)) !== "month:Jan|literal: |day:4|literal:, |year:2026|literal:, |hour:9|literal::|minute:05|literal: |dayPeriod:AM")
    return 3;
  const range = new Intl.DateTimeFormat("en", { timeZone: "UTC", month: "short", day: "numeric", year: "numeric" }).formatRangeToParts(date, next);
  if (parts(range) !== "s:month:Jan|s:literal: |s:day:4|s:literal:\u2009–\u2009|e:day:9|s:literal:, |s:year:2026") return 4;
  if (format.format !== format.format || [date, later].map(format.format).join(";") !== "Jan 4, 2026, 9:05 AM;Jan 4, 2026, 10:30 AM") return 5;
  // A UTC alias keeps its own name, case normalized, as ECMA-402 says now (V8 still gives "UTC").
  const resolved = new Intl.DateTimeFormat("en", { timeZone: "etc/gmt", hour: "numeric", minute: "numeric" }).resolvedOptions();
  if (JSON.stringify(resolved) !== '{"locale":"en","calendar":"gregory","numberingSystem":"latn","timeZone":"Etc/GMT","hourCycle":"h12","hour12":true,"hour":"numeric","minute":"2-digit"}')
    return 6;
  if (JSON.stringify(format.resolvedOptions()) !== '{"locale":"en","calendar":"gregory","numberingSystem":"latn","timeZone":"UTC","hourCycle":"h12","hour12":true,"dateStyle":"medium","timeStyle":"short"}')
    return 7;
  if (new Intl.DateTimeFormat("en", { timeZone: "-0530" }).resolvedOptions().timeZone !== "-05:30" || new Intl.DateTimeFormat().resolvedOptions().timeZone !== "UTC") return 8;
  if (!(Intl.DateTimeFormat() instanceof Intl.DateTimeFormat) || Object.prototype.toString.call(format) !== "[object Intl.DateTimeFormat]" ||
      Intl.DateTimeFormat.supportedLocalesOf(["en-GB"]).join() !== "en-GB")
    return 9;
  if (!throws(TypeError, () => new Intl.DateTimeFormat("en", { dateStyle: "short", hour: "numeric" })) ||
      !throws(RangeError, () => new Intl.DateTimeFormat("en", { timeZone: "Not a zone" })) ||
      !throws(RangeError, () => new Intl.DateTimeFormat("en", { fractionalSecondDigits: 4 })) ||
      !throws(RangeError, () => format.format(NaN)) || !throws(TypeError, () => format.formatRange(date)) ||
      !throws(TypeError, () => format.formatToParts.call({}, date)))
    return 10;
  // No date formats now, read from the clock: format, formatToParts and the bound format.
  const year = new Intl.DateTimeFormat("en", { timeZone: "UTC", year: "numeric" });
  if (year.format() !== String(new Date().getUTCFullYear()) || year.formatToParts()[0].type !== "year" ||
      typeof new Intl.DateTimeFormat("en").format.call(undefined) !== "string")
    return 11;
  // A range within a day of a date-time with seconds, which CLDR has no interval for: the date once,
  // then the two times in the fallback pattern.
  const seconds = new Intl.DateTimeFormat("en-US", { timeZone: "UTC", year: "numeric", month: "numeric", day: "numeric",
                                                     hour: "numeric", minute: "numeric", second: "numeric" });
  if (seconds.formatRange(new Date(Date.UTC(2021, 7, 4, 0, 30, 45)), new Date(Date.UTC(2021, 7, 4, 23, 30, 45))) !==
      "8/4/2021, 12:30:45 AM\u2009\u2013\u200911:30:45 PM")
    return 12;
  // Seconds with a fraction and nothing else, which no CLDR skeleton matches; arab digits write
  // their own decimal separator.
  const fraction = { second: "numeric", fractionalSecondDigits: 2, timeZone: "UTC" };
  if (new Intl.DateTimeFormat("en", fraction).format(1789) !== "1.78" ||
      new Intl.DateTimeFormat("en-u-nu-arab", fraction).format(1789) !== "\u0661\u066b\u0667\u0668")
    return 13;
  return 0;
}
