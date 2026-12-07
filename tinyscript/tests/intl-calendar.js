// Temporal in the rule-based calendars other than iso8601: each date's year, month code, era and
// lengths, dates from fields and eras, reference dates, and the checks that two calendars differ.
// Every expected value is ICU's (Node 26).
export function main() {
  const d = (iso, calendar) => Temporal.PlainDate.from(iso).withCalendar(calendar);
  const fields = (x) => [x.year, x.month, x.monthCode, x.day, x.era, x.eraYear, x.daysInMonth, x.daysInYear, x.monthsInYear, x.inLeapYear].join();
  const throws = (kind, f) => { try { f(); return false; } catch (e) { return e instanceof kind; } };
  // Adar I is a leap month: the sixth month of 5784, M05L.
  if (fields(d("2024-03-10", "hebrew")) !== "5784,6,M05L,30,am,5784,30,383,13,true") return 1;
  // Tehran's equinox moves Nowruz 2060 (2681-03-20) a day before the 33-year rule's, and that year has 366 days.
  if (fields(d("2681-04-10", "persian")) !== "2060,1,M01,22,ap,2060,31,366,12,true") return 2;
  // The Ethiopic calendar counts years before its epoch in the amete alem era.
  if (fields(d("-000500-01-01", "ethiopic")) !== "-508,5,M05,11,aa,4992,30,365,13,false") return 3;
  // islamic-tbla begins a day before islamic-civil.
  if (d("2024-03-10", "islamic-civil").monthCode + d("2024-03-10", "islamic-tbla").monthCode !== "M08M09") return 4;
  if (d("1989-01-07", "japanese").era + d("1989-01-08", "japanese").era + d("1872-12-31", "japanese").era !== "showaheiseice") return 5;
  if (fields(d("0284-08-29", "roc")) !== "-1627,8,M08,29,broc,1628,31,366,12,true") return 6;
  // From fields: era and eraYear, an alias, and a leap month a common year constrains to Adar.
  if (!Temporal.PlainDate.from({ calendar: "japanese", era: "heisei", eraYear: 1, monthCode: "M01", day: 4 }).equals(d("1989-01-04", "japanese"))) return 7;
  if (Temporal.PlainDate.from({ calendar: "gregory", era: "bc", eraYear: 44, month: 3, day: 15 }).year !== -43) return 8;
  if (Temporal.PlainDate.from({ calendar: "hebrew", year: 5783, monthCode: "M05L", day: 1 }).monthCode !== "M06") return 9;
  if (!throws(RangeError, () => Temporal.PlainDate.from({ calendar: "hebrew", year: 5783, monthCode: "M05L", day: 1 }, { overflow: "reject" }))) return 10;
  if (Temporal.PlainDate.from({ year: 1445, month: 12, day: 25, calendar: "islamicc" }).calendarId !== "islamic-civil") return 11;
  // A month-day's reference date is the latest on or before 1972-12-31; a year-month's its month's first day.
  if (Temporal.PlainMonthDay.from({ calendar: "hebrew", monthCode: "M05L", day: 30 }).toString() !== "1970-03-08[u-ca=hebrew]") return 12;
  if (d("2024-03-10", "coptic").toPlainYearMonth().toString() !== "2024-03-10[u-ca=coptic]") return 13;
  if (d("2024-03-10", "persian").toString() !== "2024-03-10[u-ca=persian]") return 14;
  // Two calendars: not equal, and no difference between them; the short string forms are ISO's only.
  if (d("2024-03-10", "gregory").equals(Temporal.PlainDate.from("2024-03-10"))) return 15;
  if (!throws(RangeError, () => d("2024-03-10", "gregory").until(Temporal.PlainDate.from("2024-03-11")))) return 16;
  if (!throws(RangeError, () => Temporal.PlainYearMonth.from("2022-09[u-ca=hebrew]"))) return 17;
  if (!throws(RangeError, () => Temporal.PlainDate.from({ year: 1500, month: 1, day: 1, calendar: "islamic" }))) return 18;
  return 0;
}
