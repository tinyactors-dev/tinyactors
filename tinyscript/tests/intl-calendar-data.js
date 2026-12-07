// Calendar tables from the host (intl.calendarData): run with --locale-data tests/intl-data, whose
// calendars/ holds chinese for 2020 to 2030 and islamic-umalqura for 1440 to 1450 AH
// (tools/intl-calendar-data.mjs); without it, or outside those years, the engine approximates them
// (chinese by the mean moon and sun, corrected; umalqura by islamic-civil). The expected lines are
// ICU's (Node 26) with the data and where the approximation agrees with it.
export function main() {
  // A bag's calendar read once, the call replayed across the host's request for its table.
  let reads = 0;
  const bag = { get calendar() { reads++; return "chinese"; }, year: 2023, monthCode: "M02L", day: 1 };
  const leap = Temporal.PlainDate.from(bag);
  console.log(leap.toString(), leap.monthsInYear, leap.inLeapYear, leap.month, leap.daysInMonth, reads);
  // Chinese New Year 2025 and 2033 (2033 is outside the table: the approximation).
  for (const year of [2025, 2033]) {
    const date = Temporal.PlainDate.from({ calendar: "chinese", year, month: 1, day: 1 });
    console.log(date.withCalendar("iso8601").toString(), date.monthsInYear);
  }
  // Ramadan 1445 and 1446 AH, Umm al-Qura's lengths; 1460 AH is islamic-civil's.
  for (const text of ["2024-03-11", "2025-03-01", "2038-08-03"]) {
    const date = Temporal.PlainDate.from(text).withCalendar("islamic-umalqura");
    console.log(text, date.year, date.monthCode, date.day, date.daysInMonth);
  }
  // The calendar's own arithmetic: months counted across a leap month, a month code kept when the
  // year changes (Adar I constrained in a common year, rejected), and until in years and months.
  const adar = Temporal.PlainDate.from({ calendar: "hebrew", year: 5784, monthCode: "M05L", day: 30 });
  console.log(adar.add({ years: 1 }).toString(), adar.add({ months: 1 }).monthCode, adar.with({ year: 5785 }).monthCode);
  try { adar.add({ years: 1 }, { overflow: "reject" }); } catch (error) { console.log(error.name); }
  const chinese = Temporal.PlainDate.from({ calendar: "chinese", year: 2023, monthCode: "M01", day: 15 });
  console.log(chinese.add({ months: 2 }).monthCode, chinese.until(chinese.add({ months: 13 }), { largestUnit: "years" }).toString());
  const ramadan = Temporal.PlainYearMonth.from({ calendar: "islamic-umalqura", year: 1445, monthCode: "M09" });
  console.log(ramadan.add({ months: 3 }).toString(), ramadan.subtract({ years: 1 }).monthCode);
}
