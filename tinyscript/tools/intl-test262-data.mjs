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
// The calendars other than the Gregorian (date.cal.) and the zones' names (date.zone.) are kept
// only for a locale that lists them; "en" has only its zones' names, which the engine asks the host
// for when a format shows one (the rest of "en" is built in).
// The lists below are what a run of intl402 asks the host for and the tests that then pass read,
// found by logging the files the CLI opens; a locale a test only probes for (testIntl.js) is
// left out, and the host answers null for it. An alias the tests name gets its own file. The
// tabled calendars' replies to intl.calendarData are intl-data/calendars/<name>.cbor
// (tools/intl-calendar-data.mjs).
//
// The zones are those the tests under TEST262_DIR's test/intl402 and test/built-ins/Temporal name,
// quoted or in an annotation. A zone a test computes with gets its whole rules; one named only to
// be compared with itself or its Links (the tests that list every zone and Link) gets rules cut to
// the offset at 1970, so the pack stays small: a Link and its zone get the same rules, whole when
// any zone of the group is whole. UTC's aliases and the Etc/GMT zones are the engine's own.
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
  ['en', 'en', ['date.zone.']],
  ['ar', 'ar', [...hours, 'plural.']], ['ar-EG', 'ar-EG', ['number.defaultNumberingSystem']], ['de', 'de', ['number.', 'plural.', 'unit.', 'date.']], ['en-IN', 'en-IN', ['number.']], ['es', 'es', ['list.']], ['fa', 'fa', ['plural.']], ['fr', 'fr', [...hours, 'plural.']], ['gv', 'gv', ['plural.']],
  ['hi', 'hi', hours], ['it', 'it', hours], ['ja', 'ja', ['number.', 'plural.', 'unit.', ...hours]],
  ['ko', 'ko', ['number.', 'plural.', 'unit.', ...hours]], ['ln', 'ln', []], ['pl', 'pl', ['number.', 'plural.', 'relative.']], ['pt-PT', 'pt-PT', ['number.', 'plural.']], ['si', 'si', []], ['sl', 'sl', ['plural.']], ['sr', 'sr', []], ['th', 'th', []],
  ['zh', 'zh', [...hours, 'date.cal.']], ['zh-TW', 'zh-Hant', ['number.', 'plural.', 'unit.']],
];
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
          (prefixes && !prefixes.some((prefix) => `${section}.${key}`.startsWith(prefix))) ||
          (section === 'date' && /^(cal|zone)\./.test(key) && !prefixes?.includes(`date.${key.split('.')[0]}.`))) delete keys[key];
    if (!Object.keys(keys).length) delete data[section];
  }
  write(path.join(out, 'intl-data', `${tag}.json`), data);
}
// The calendars whose years come from a table (intl.calendarData), over the years the tests use;
// outside them the engine's arithmetic approximates them (umalqura is islamic-civil outside its
// table's years, as in ICU).
for (const [calendar, from, to] of [['chinese', 1600, 2500], ['dangi', 1600, 2500], ['islamic-umalqura', 1300, 1600]]) {
  const file = path.join(out, 'intl-data', 'calendars', `${calendar}.cbor`);
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, execFileSync(process.execPath, [path.join(tools, 'intl-calendar-data.mjs'), calendar, String(from), String(to)]));
}
// A name Node's Temporal takes as a zone the engine asks the host for, as Temporal writes it.
const named = (name) => {
  try {
    const id = new Temporal.ZonedDateTime(0n, name).timeZoneId;
    return /^[+-]|^(etc\/)?(utc|uct|universal|zulu|greenwich|gmt([+-]?\d+)?)$/i.test(id) ? null : id;
  } catch {
    return null;
  }
};
// Each zone a test names, quoted or in an annotation: whole when the test computes with it, else
// listed, in the tests that list every zone and Link.
const whole = new Set(), listed = new Set();
for (const dir of ['intl402', 'built-ins/Temporal'])
  for (const file of fs.readdirSync(path.join(test262, 'test', dir), { recursive: true })) {
    if (!file.endsWith('.js')) continue;
    const text = fs.readFileSync(path.join(test262, 'test', dir, file), 'utf8');
    const names = text.includes('timeZoneIdentifiers') || path.basename(file).startsWith('links') ? listed : whole;
    for (const [, quoted, annotated] of text.matchAll(/['"]([A-Za-z]+(?:\/[\w+-]+)+|[A-Z][A-Za-z0-9+-]+)['"]|\[!?([A-Za-z]+(?:\/[\w+-]+)+)\]/g)) {
      const zone = named(quoted ?? annotated);
      if (zone) names.add(zone);
    }
  }
const primary = (zone) => node('intl-time-zone-data.mjs', [zone, '2099', '2100']).primary;
const primaries = new Set([...whole].map(primary));
for (const zone of [...new Set([...whole, ...listed])].sort()) {
  const rules = node('intl-time-zone-data.mjs', [`--cldr=${cldr}`, zone]);
  if (!primaries.has(rules.primary)) {
    const at1970 = rules.transitions.findLast(([instant]) => instant <= 0);
    rules.initialOffset = at1970 ? at1970[1] : rules.initialOffset;
    rules.transitions = [];
  }
  write(path.join(out, 'intl-zones', `${zone}.json`), rules);
}
