// Writes a calendar's table of years in the form a host answers intl.calendarData with
// (spec/host-protocol-v2.xml), as CBOR, from the calendar data of the Node that runs it (node 26 or
// later, whose Temporal reads ICU's):
//
//   node tools/intl-calendar-data.mjs chinese 1600 2500 > test262/intl-data/calendars/chinese.cbor
//
// The reply is the map {"calendar": text, "firstYear": int, "firstDay": int, "years": [int, ...]}:
// the calendar's identifier, the first year of the table (the year Temporal's year getter gives),
// that year's first day in days from 1970-01-01, and a number for each year from FROM to TO: bit i
// set when month i + 1 of the year has 30 days, and in bits 13 to 16 the leap month's ordinal (0
// when the year has none).
const [calendar, from, to] = process.argv.slice(2);
if (!['chinese', 'dangi', 'islamic-umalqura'].includes(calendar) || !from || !to) {
  process.stderr.write('usage: node tools/intl-calendar-data.mjs chinese|dangi|islamic-umalqura FROM_YEAR TO_YEAR\n');
  process.exit(2);
}
const first = Number(from), last = Number(to);
const years = [];
for (let year = first; year <= last; year++) {
  const start = Temporal.PlainDate.from({ calendar, year, month: 1, day: 1 });
  let word = 0;
  for (let month = 1; month <= start.monthsInYear; month++) {
    const date = start.with({ month });
    if (date.daysInMonth === 30) word |= 1 << (month - 1);
    if (date.monthCode.endsWith('L')) word |= month << 13;
  }
  years.push(word);
}
const firstDay = Temporal.PlainDate.from({ calendar, year: first, month: 1, day: 1 }).withCalendar('iso8601')
  .since('1970-01-01', { largestUnit: 'days' }).days;

const bytes = [];
const head = (major, n) => {
  if (n < 24) bytes.push((major << 5) | n);
  else if (n < 256) bytes.push((major << 5) | 24, n);
  else if (n < 65536) bytes.push((major << 5) | 25, n >> 8, n & 255);
  else bytes.push((major << 5) | 26, n >>> 24, (n >> 16) & 255, (n >> 8) & 255, n & 255);
};
const text = (s) => { const encoded = new TextEncoder().encode(s); head(3, encoded.length); bytes.push(...encoded); };
const integer = (n) => (n < 0 ? head(1, -1 - n) : head(0, n));
head(5, 4);
text('calendar'); text(calendar);
text('firstYear'); integer(first);
text('firstDay'); integer(firstDay);
text('years'); head(4, years.length); years.forEach(integer);
process.stdout.write(Uint8Array.from(bytes));
