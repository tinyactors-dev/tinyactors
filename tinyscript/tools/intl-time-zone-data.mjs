// Writes a time zone's rules in the form a host answers intl.timeZone with (spec/host-protocol-v2.xml),
// from the time zone data of the Node that runs it (node 26 or later, whose Temporal reads ICU's copy
// of tzdata):
//
//   node tools/intl-time-zone-data.mjs America/New_York [FROM_YEAR TO_YEAR] > tests/intl-zones/America/New_York.json
//
// The rules are {"id", "primary", "initialOffset", "transitions": [[instant, offset], ...]}: the
// zone's name in its canonical case, as Temporal reports it (a Link's own name), the identifier of
// the zone it is, which every Link to that zone shares (ICU's canonical name), its
// offset before the first transition, and from each transition's instant on the offset that holds,
// all in milliseconds, instants ascending. The transitions are Temporal's, from the first one on to
// the start of TO_YEAR (default 2100), or from the start of FROM_YEAR when it is given.
import fs from 'fs';
import path from 'path';

const options = process.argv.slice(2).filter((arg) => arg.startsWith('--'));
const [name, from, to = '2100'] = process.argv.slice(2).filter((arg) => !arg.startsWith('--'));
const cldr = options.find((arg) => arg.startsWith('--cldr='))?.slice('--cldr='.length);
if (!name) {
  process.stderr.write('usage: node tools/intl-time-zone-data.mjs [--cldr=CLDR_DIR] ZONE [FROM_YEAR TO_YEAR]\n');
  process.exit(2);
}
const id = new Temporal.ZonedDateTime(0n, name).timeZoneId;
// tzdata 2024b made the POSIX-style zones Links, which ICU 78 still keeps as zones of their own.
const links2024b = { EST5EDT: 'America/New_York', CST6CDT: 'America/Chicago', MST7MDT: 'America/Denver', PST8PDT: 'America/Los_Angeles' };
const icuPrimary = new Intl.DateTimeFormat('en', { timeZone: name }).resolvedOptions().timeZone;
const primary = links2024b[icuPrimary] ?? icuPrimary;
const zoned = (epoch) => new Temporal.ZonedDateTime(epoch, id);
const start = from ? BigInt(Date.UTC(Number(from), 0, 1)) * 1000000n : -8640000000000000000000n;
const end = BigInt(Date.UTC(Number(to), 0, 1)) * 1000000n;
const milliseconds = (time) => time.offsetNanoseconds / 1e6;
const initialOffset = milliseconds(zoned(start));
const transitions = [];
for (let time = zoned(start).getTimeZoneTransition('next'); time && time.epochNanoseconds < end; time = time.getTimeZoneTransition('next'))
  transitions.push([time.epochMilliseconds, milliseconds(time)]);
// With --cldr (CLDR_DIR holding cldr-core 48), the metazones whose names the zone is written with:
// [[instant, metazone], ...], from each instant on (the first from the beginning of time).
const rules = { id, primary, initialOffset, transitions };
if (cldr) {
  const info = JSON.parse(fs.readFileSync(path.join(cldr, 'cldr-core', 'supplemental', 'metaZones.json'), 'utf8')).supplemental.metaZones.metazoneInfo.timezone;
  const periods = [icuPrimary, primary].map((zone) => zone.split('/').reduce((node, part) => node?.[part], info)).find(Array.isArray);
  if (periods)
    rules.metazones = periods.map(({ usesMetazone: { _mzone, _from } }) => [_from ? Date.parse(_from.replace(' ', 'T') + 'Z') : -8.64e15, _mzone]);
}
process.stdout.write(JSON.stringify(rules) + '\n');
