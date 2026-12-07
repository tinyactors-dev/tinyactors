// Temporal (p4-temporal) over the iso8601 calendar, UTC and fixed-offset time zones: each type's
// construction, parsing, fields, arithmetic, differences, rounding and strings, and Temporal.Now
// on the clock effect. Returns 0, or the number of the first check that failed.
export function main() {
  const T = Temporal;
  if (Object.prototype.toString.call(T) !== "[object Temporal]" || T.PlainDate.length !== 3 ||
      T.Duration.prototype.round.length !== 1 || typeof T.Now.instant !== "function") return 1;
  const d = new T.Duration(1, 2, 0, 3, 4, 5, 6, 7, 8, 9);
  if (d.toString() !== "P1Y2M3DT4H5M6.007008009S" || d.negated().toString() !== "-P1Y2M3DT4H5M6.007008009S" ||
      d.sign !== 1 || T.Duration.from("PT0S").blank !== true) return 2;
  if (T.Duration.from("PT90M").round({ largestUnit: "hour" }).toString() !== "PT1H30M" ||
      T.Duration.from({ hours: 25 }).total("day") !== 25 / 24 || T.Duration.compare("P1D", "PT24H") !== 0 ||
      T.Duration.from("P1M").total({ unit: "day", relativeTo: "2020-02-01" }) !== 29) return 3;
  const leap = new T.PlainDate(2024, 2, 29);
  if (leap.dayOfWeek !== 4 || leap.dayOfYear !== 60 || leap.weekOfYear !== 9 || !leap.inLeapYear ||
      leap.monthCode !== "M02" || leap.add({ years: 1 }).toString() !== "2025-02-28") return 4;
  try { leap.add({ years: 1 }, { overflow: "reject" }); return 5; } catch (e) { if (!(e instanceof RangeError)) return 5; }
  if (leap.until("2025-03-01", { largestUnit: "month" }).toString() !== "P12M1D" ||
      leap.since("2024-01-31").toString() !== "P29D" ||
      T.PlainDate.from({ year: 2020, monthCode: "M05", day: 31 }).with({ month: 6 }).toString() !== "2020-06-30") return 6;
  const dt = T.PlainDateTime.from("2020-01-01T10:20:30.123456789");
  if (dt.round({ smallestUnit: "minute" }).toString() !== "2020-01-01T10:21:00" ||
      dt.toString({ fractionalSecondDigits: 2 }) !== "2020-01-01T10:20:30.12" ||
      dt.round("day").toString() !== "2020-01-01T00:00:00") return 7;
  if (new T.PlainTime(13, 5).add({ hours: 12 }).toString() !== "01:05:00" ||
      T.PlainTime.from("T10:00").until("12:30", { largestUnit: "minute" }).toString() !== "PT150M") return 8;
  if (T.PlainYearMonth.from("2019-12").add({ months: 2 }).toString() !== "2020-02" ||
      T.PlainMonthDay.from("--02-29").toPlainDate({ year: 2021 }).toString() !== "2021-02-28" ||
      T.PlainYearMonth.compare("2020-01", "2019-12") !== 1) return 9;
  const i = T.Instant.from("2020-01-01T00:00:00+02:00");
  if (i.toString() !== "2019-12-31T22:00:00Z" || i.epochMilliseconds !== 1577829600000 ||
      i.epochNanoseconds !== 1577829600000000000n || T.Instant.fromEpochMilliseconds(-1).toString() !== "1969-12-31T23:59:59.999Z") return 10;
  const z = i.toZonedDateTimeISO("+05:30");
  if (z.toString() !== "2020-01-01T03:30:00+05:30[+05:30]" || z.hour !== 3 || z.offset !== "+05:30" ||
      z.timeZoneId !== "+05:30" || !z.equals("2020-01-01T03:30+05:30[+05:30]")) return 11;
  if (T.ZonedDateTime.from("2020-03-08T02:30[UTC]").add({ days: 1, hours: 1 }).toString() !== "2020-03-09T03:30:00+00:00[UTC]" ||
      z.until(z.add({ hours: 49 }), { largestUnit: "day" }).toString() !== "P2DT1H") return 12;
  try { T.ZonedDateTime.from("2020-01-01T00:00+01:00[+02:00]"); return 13; } catch (e) { if (!(e instanceof RangeError)) return 13; }
  try { T.PlainDate.from("2020-01-01[u-ca=hebrew]"); return 14; } catch (e) { if (!(e instanceof RangeError)) return 14; }
  if (new Date(0).toTemporalInstant().toString() !== "1970-01-01T00:00:00Z") return 15;
  if (!(T.Now.instant() instanceof T.Instant) || T.Now.timeZoneId() !== "UTC" ||
      T.Now.zonedDateTimeISO("+01:00").offset !== "+01:00" || !(T.Now.plainDateISO() instanceof T.PlainDate)) return 16;
  // A property bag or options object that is a Proxy, or has getters: each read runs the guest
  // code once, in the specification's order.
  const log = [];
  const bag = new Proxy({ year: 2021, month: 2, day: 3 }, { get(target, key) { log.push(String(key)); return target[key]; } });
  const options = { get overflow() { log.push("overflow"); return { toString() { log.push("toString"); return "reject"; } }; } };
  if (T.PlainDate.from(bag, options).toString() !== "2021-02-03" ||
      log.join() !== "calendar,day,month,monthCode,year,overflow,toString") return 17;
  // Every option is read before one is rejected; a new target's prototype getter runs; Now takes
  // any offset.
  log.length = 0;
  const reader = new Proxy({ largestUnit: "week", smallestUnit: "hour" }, { get(target, key) { log.push(String(key)); return target[key]; } });
  try { i.since(i, reader); return 18; } catch (e) {
    if (!(e instanceof RangeError) || log.join() !== "largestUnit,roundingIncrement,roundingMode,smallestUnit") return 18;
  }
  const target = function () {}.bind();
  Object.defineProperty(target, "prototype", { get() { log.push("prototype"); return T.PlainTime.prototype; } });
  if (Reflect.construct(T.PlainDate, [2020, 1, 1], target).toString !== T.PlainTime.prototype.toString ||
      T.Now.zonedDateTimeISO("+05:45").offset !== "+05:45") return 19;
  return 0;
}
