// Temporal objects in Intl.DateTimeFormat and the Temporal types' toLocaleString (ECMA-402's Temporal
// integration), over the built-in "en" data. A plain date, time or date-time is a wall-clock time
// (the DateTimeFormat's zone does not move it); an Instant is formatted in the DateTimeFormat's zone
// with date and time by default; a ZonedDateTime only through its toLocaleString, in its own zone.
// Each kind's format keeps the options it can show and fails with a TypeError when none is left.
// The expected strings are ICU's (Node 26), but where V8's Temporal departs from ECMA-402: PlainTime
// with hour12 false is "09:05:07", as Date.prototype.toLocaleTimeString gives (V8 ignores the
// option), and a lone era option keeps the date's defaults, "3/15/2024 AD" (V8: "AD"; test262's
// PlainDate era.js expects the month first). The iso8601 calendar, which a year-month or a
// month-day needs, formats with the Gregorian patterns (ICU's own iso8601 ones say "2024 March").
export function main() {
  const out = [];
  const t = (label, f) => { try { out.push(label + " " + JSON.stringify(f())); } catch (e) { out.push(label + " " + e.constructor.name); } };
  const date = new Temporal.PlainDate(2024, 3, 15);
  const dateTime = new Temporal.PlainDateTime(2024, 3, 15, 13, 45, 30, 123);
  const time = new Temporal.PlainTime(23, 30, 5);
  const instant = new Temporal.Instant(1710510330123456789n);
  const zoned = new Temporal.ZonedDateTime(1710510330123456789n, "+05:30");
  const east = new Intl.DateTimeFormat("en", {timeZone: "+14:00"});
  const utc = new Intl.DateTimeFormat("en", {timeZone: "UTC"});
  t("date in +14:00", () => east.format(date));
  t("date-time in +14:00", () => east.format(dateTime));
  t("time in +14:00", () => east.format(time));
  t("instant in +14:00", () => east.format(instant));
  t("instant, number", () => [utc.format(instant), utc.format(1710510330123)]);
  t("zoned", () => utc.format(zoned));
  t("date, hour", () => new Intl.DateTimeFormat("en", {hour: "numeric"}).format(date));
  t("date, year and hour", () => new Intl.DateTimeFormat("en", {year: "numeric", hour: "numeric"}).format(date));
  t("date-time, year and hour", () => new Intl.DateTimeFormat("en", {year: "numeric", hour: "numeric"}).format(dateTime));
  t("time, weekday", () => new Intl.DateTimeFormat("en", {weekday: "long"}).format(time));
  t("date, era", () => new Intl.DateTimeFormat("en", {era: "short"}).format(date));
  t("date-time, zone name", () => new Intl.DateTimeFormat("en", {timeZoneName: "short", timeZone: "UTC"}).format(dateTime));
  t("instant, zone name", () => new Intl.DateTimeFormat("en", {timeZoneName: "short", timeZone: "UTC"}).format(instant));
  t("date, full and short", () => new Intl.DateTimeFormat("en", {dateStyle: "full", timeStyle: "short"}).format(date));
  t("date-time, full and full", () => new Intl.DateTimeFormat("en", {dateStyle: "full", timeStyle: "full", timeZone: "UTC"}).format(dateTime));
  t("time, long time", () => new Intl.DateTimeFormat("en", {timeStyle: "long", timeZone: "UTC"}).format(time));
  t("time, date style", () => new Intl.DateTimeFormat("en", {dateStyle: "long"}).format(time));
  t("date, time style", () => new Intl.DateTimeFormat("en", {timeStyle: "long"}).format(date));
  t("year-month", () => utc.format(new Temporal.PlainYearMonth(2024, 3)));
  t("iso8601 year-month, month-day", () => [new Temporal.PlainYearMonth(2024, 3).toLocaleString("en-u-ca-iso8601", {dateStyle: "full"}),
                                            new Temporal.PlainMonthDay(3, 15).toLocaleString("en", {calendar: "iso8601"}),
                                            new Intl.DateTimeFormat("en", {calendar: "iso8601"}).resolvedOptions().calendar]);
  t("range of dates", () => utc.formatRange(date, new Temporal.PlainDate(2024, 3, 20)));
  t("range of times", () => utc.formatRange(new Temporal.PlainTime(9), time));
  t("range of mixed", () => utc.formatRange(date, dateTime));
  t("range of date and number", () => utc.formatRange(date, 0));
  t("parts of time", () => utc.formatToParts(time).map(part => part.type + ":" + part.value).join());
  t("toLocaleString", () => [date.toLocaleString("en"), dateTime.toLocaleString("en"), time.toLocaleString("en"),
                             instant.toLocaleString("en", {timeZone: "UTC"}), zoned.toLocaleString("en")]);
  t("toLocaleString options", () => [date.toLocaleString("en", {month: "long"}), time.toLocaleString("en", {hour12: false}),
                                     zoned.toLocaleString("en", {hour: "numeric"}), zoned.toLocaleString("en", {dateStyle: "medium"})]);
  t("date, time style option", () => date.toLocaleString("en", {timeStyle: "short"}));
  t("zoned, time zone option", () => zoned.toLocaleString("en", {timeZone: "UTC"}));
  t("Etc/GMT zone", () => { const etc = zoned.withTimeZone("etc/gmt-14"); return [etc.timeZoneId, etc.toString(), etc.toLocaleString("en", {timeStyle: "short"}),
                                                                                   etc.equals(zoned.withTimeZone("+14:00"))]; });
  t("duration", () => new Temporal.Duration(1, 2, 0, 3, 4).toLocaleString("en", {style: "narrow"}));
  t("duration string", () => [new Intl.DurationFormat("en").format("P1Y2M3W4DT5H6M7.008S"), new Intl.DurationFormat("en").format("PT0S")]);
  t("bad duration string", () => new Intl.DurationFormat("en").format("1 year"));
  console.log(out.join("\n"));
  return 0;
}
