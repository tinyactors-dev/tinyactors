// Writes a time zone's rules in the form a host answers intl.timeZone with (spec/host-protocol-v2.xml),
// from the time zone data of the Node that runs it (ICU's copy of tzdata):
//
//   node tools/intl-time-zone-data.mjs America/New_York [FROM_YEAR TO_YEAR] > tests/intl-zones/America/New_York.json
//
// The rules are {"id", "initialOffset", "transitions": [[instant, offset], ...]}: the zone's
// canonical name, its offset before the first transition, and from each transition's instant on
// the offset that holds, all in milliseconds, instants ascending. Transitions are found between
// the two years (default 1970 and 2040) by checking the offset each day and bisecting each change
// to the minute.
const [name, from = '1970', to = '2040'] = process.argv.slice(2);
if (!name) {
  process.stderr.write('usage: node tools/intl-time-zone-data.mjs ZONE [FROM_YEAR TO_YEAR]\n');
  process.exit(2);
}
const id = new Intl.DateTimeFormat('en', { timeZone: name }).resolvedOptions().timeZone;
const format = new Intl.DateTimeFormat('en', { timeZone: id, timeZoneName: 'longOffset' });
const offset = (time) => {
  const text = format.formatToParts(time).find((part) => part.type === 'timeZoneName').value;
  const match = /GMT(?:([+-])(\d\d):(\d\d))?/.exec(text);
  return match[1] ? (match[1] === '-' ? -1 : 1) * (Number(match[2]) * 60 + Number(match[3])) * 60000 : 0;
};
const minute = 60000, day = 86400000;
let time = Date.UTC(Number(from), 0, 1);
const end = Date.UTC(Number(to), 0, 1);
const initialOffset = offset(time);
const transitions = [];
let current = initialOffset;
for (; time < end; time += day) {
  const next = offset(time + day);
  if (next === current) continue;
  let low = time, high = time + day; // offset(low) is current, offset(high) next
  while (high - low > minute) {
    const middle = low + Math.floor((high - low) / 2 / minute) * minute;
    if (offset(middle) === current) low = middle;
    else high = middle;
  }
  transitions.push([high, next]);
  current = next;
}
process.stdout.write(JSON.stringify({ id, initialOffset, transitions }) + '\n');
