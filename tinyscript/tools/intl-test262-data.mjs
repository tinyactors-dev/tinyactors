// Writes the host locale pack test262/run-one.sh gives intl402's tests (--locale-data and
// --time-zone-data): the data a host answers intl.localeData and intl.timeZone with, for only the
// locales and zones those tests ask for, so Tinyscript's intl.localeData protocol runs end to end
// against them while the engine keeps only its built-in "en".
//
//   node tools/intl-test262-data.mjs CLDR_DIR TEST262_DIR
//
// CLDR_DIR holds the cldr-core, cldr-numbers-full, cldr-dates-full, cldr-misc-full,
// cldr-localenames-full and cldr-units-full packages, version 48 (npm install cldr-core@48 ...),
// as tools/intl-locale-data.mjs reads them; the zones come from the Node that runs it (node 26,
// ICU 78), as tools/intl-time-zone-data.mjs reads them. Each locale's file is that tool's output
// pruned to what the tests read: no display names (DisplayNames' tests check options, not names),
// only the currencies they format, and for a locale whose tests read only part of its data (the
// default hour cycle, or only that the locale is supported) only the keys under the prefixes
// listed, which the protocol allows: the engine takes "en"'s value for a key a host leaves out.
// The lists below are what a run of intl402 asks the host for and the tests that then pass read,
// found by logging the files the CLI opens; a locale a test only probes for (testIntl.js) is
// left out, and the host answers null for it. An alias the tests name gets its own file.
//
// The zones listed below are the ones the tests compute with, and get their whole rules. Every
// other zone a test under TEST262_DIR's test/intl402 and test/built-ins/Temporal quotes is named
// only to be compared with itself or its Links (the case-insensitivity and Link tests), and gets
// rules cut to the offset at 1970, so the pack stays small: a Link and its zone get the same rules,
// whole when any zone of the group is listed. UTC's aliases and Etc/GMT zones are the engine's own.
import { execFileSync } from 'child_process';
import fs from 'fs';
import path from 'path';
import { fileURLToPath } from 'url';

const [cldr, test262] = process.argv.slice(2);
if (!cldr || !test262) {
  process.stderr.write('usage: node tools/intl-test262-data.mjs CLDR_DIR TEST262_DIR\n');
  process.exit(2);
}
const tools = path.dirname(fileURLToPath(import.meta.url));
const out = path.join(tools, '..', 'test262');

// The file's tag, which the data names as its locale, the CLDR locale it is made from, and the
// "section.key" prefixes it keeps (all of its sections when there is no list).
const hours = ['date.hourCycle', 'date.timeFormat.', 'date.timeSkeleton.'];
const locales = [
  ['ar', 'ar', hours], ['de', 'de', ['number.', 'plural.', 'unit.', 'date.']], ['en-IN', 'en-IN', ['number.']], ['es', 'es', ['list.']], ['fr', 'fr', hours],
  ['hi', 'hi', hours], ['it', 'it', hours], ['ja', 'ja', ['number.', 'plural.', 'unit.', ...hours]],
  ['ko', 'ko', ['number.', 'plural.', 'unit.', ...hours]], ['pl', 'pl', ['number.', 'plural.', 'relative.']], ['sr', 'sr', []],
  ['zh', 'zh', hours], ['zh-TW', 'zh-Hant', ['number.', 'plural.', 'unit.']],
];
const zones = ['Africa/Abidjan', 'Africa/Bissau', 'Africa/Cairo', 'Africa/Monrovia', 'Africa/Tunis', 'America/Adak', 'America/Anchorage',
  'America/Argentina/Tucuman', 'America/Atka', 'America/Belem', 'America/Boa_Vista', 'America/Fortaleza', 'America/Indiana/Knox',
  'America/Kentucky/Louisville', 'America/Knox_IN', 'America/Los_Angeles', 'America/Maceio', 'America/New_York', 'America/Noronha',
  'America/Recife', 'America/Sao_Paulo', 'America/Toronto', 'America/Vancouver', 'Arctic/Longyearbyen', 'Asia/Ashgabat',
  'Asia/Ashkhabad', 'Asia/Calcutta', 'Asia/Colombo', 'Asia/Dacca', 'Asia/Dhaka', 'Asia/Istanbul', 'Asia/Kolkata', 'Asia/Macao',
  'Asia/Macau', 'Asia/Makassar', 'Asia/Thimbu', 'Asia/Thimphu', 'Asia/Tokyo', 'Asia/Ujung_Pandang', 'Asia/Ulaanbaatar',
  'Asia/Ulan_Bator', 'Atlantic/Jan_Mayen', 'Australia/Canberra', 'Australia/Sydney', 'Europe/Amsterdam', 'Europe/Berlin',
  'Europe/Bratislava', 'Europe/Istanbul', 'Europe/London', 'Europe/Madrid', 'Europe/Moscow', 'Europe/Paris', 'Europe/Prague',
  'Europe/Riga', 'Europe/Rome', 'Europe/Simferopol', 'Europe/Tirane', 'Europe/Vienna', 'Pacific/Apia', 'Pacific/Chuuk', 'Pacific/Niue',
  'Pacific/Port_Moresby', 'Pacific/Truk'];
const currencies = new Set(['USD', 'EUR', 'CLF', 'KMF', 'IQD', 'CNY', 'JPY']);

const node = (script, args) => JSON.parse(execFileSync(process.execPath, [path.join(tools, script), ...args], { encoding: 'utf8' }));
const write = (file, data) => {
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, JSON.stringify(data) + '\n');
};

fs.rmSync(path.join(out, 'intl-data'), { recursive: true, force: true });
fs.rmSync(path.join(out, 'intl-zones'), { recursive: true, force: true });
for (const [tag, source, prefixes] of locales) {
  const data = node('intl-locale-data.mjs', [cldr, source]);
  data.locale = tag;
  delete data.names;
  for (const [section, keys] of Object.entries(data)) {
    if (section === 'locale') continue;
    for (const key of Object.keys(keys))
      if ((section === 'number' && key.startsWith('currency.') && !currencies.has(key.split('.')[1])) ||
          (prefixes && !prefixes.some((prefix) => `${section}.${key}`.startsWith(prefix)))) delete keys[key];
    if (!Object.keys(keys).length) delete data[section];
  }
  write(path.join(out, 'intl-data', `${tag}.json`), data);
}
// A quoted name Node's Temporal takes as a zone the engine asks the host for, as Temporal writes it.
const named = (name) => {
  try {
    const id = new Temporal.ZonedDateTime(0n, name).timeZoneId;
    return /^[+-]|^(etc\/)?(utc|uct|universal|zulu|greenwich|gmt([+-]?\d+)?)$/i.test(id) ? null : id;
  } catch {
    return null;
  }
};
const quoted = new Set();
for (const dir of ['intl402', 'built-ins/Temporal'])
  for (const file of fs.readdirSync(path.join(test262, 'test', dir), { recursive: true }))
    if (file.endsWith('.js'))
      for (const [, name] of fs.readFileSync(path.join(test262, 'test', dir, file), 'utf8').matchAll(/['"]([A-Za-z]+(?:\/[\w+-]+)+|[A-Z][A-Za-z0-9+-]+)['"]/g))
        if (named(name)) quoted.add(named(name));
const primary = (zone) => new Intl.DateTimeFormat('en', { timeZone: zone }).resolvedOptions().timeZone;
const whole = new Set(zones.map(primary));
for (const zone of [...new Set([...zones, ...quoted])].sort()) {
  const rules = node('intl-time-zone-data.mjs', [zone]);
  if (!whole.has(rules.primary)) {
    const at1970 = rules.transitions.findLast(([instant]) => instant <= 0);
    rules.initialOffset = at1970 ? at1970[1] : rules.initialOffset;
    rules.transitions = [];
  }
  write(path.join(out, 'intl-zones', `${zone}.json`), rules);
}
