// Writes a locale's data in the form a host answers intl.localeData with (spec/host-protocol-v2.xml),
// from CLDR's JSON (the cldr-core, cldr-numbers-full, cldr-dates-full, cldr-misc-full,
// cldr-localenames-full and cldr-units-full packages, version 48 to match tools/intl-data.mjs):
//
//   node tools/intl-locale-data.mjs CLDR_DIR de > tests/intl-data/de.json
//   node tools/intl-locale-data.mjs CLDR_DIR en --c > src/intl-en.inc
//
// The data is a map: "locale", the locale it is for, then one map per section ("number", "plural",
// ...) whose keys are dotted paths into the section ("pattern.decimal", "currency.EUR.symbol").
// A host may leave out any section or key: the engine takes the built-in "en" value instead. With
// --c, the "en" data and the supplemental tables (currency digits) are written as C for
// src/intl-en.inc, the built-in data intl-data.c reads.
import fs from 'fs';
import path from 'path';

const [cldr, locale, mode] = process.argv.slice(2);
if (!cldr || !locale) {
  process.stderr.write('usage: node tools/intl-locale-data.mjs CLDR_DIR LOCALE [--c]\n');
  process.exit(2);
}
const read = (pkg, file) => JSON.parse(fs.readFileSync(path.join(cldr, pkg, file), 'utf8'));
const main = (pkg, file) => {
  const json = read(pkg, `main/${locale}/${file}`);
  return Object.values(json.main)[0];
};

const number = {};
const numbers = main('cldr-numbers-full', 'numbers.json').numbers;
const system = 'latn';
const symbols = numbers[`symbols-numberSystem-${system}`];
for (const key of ['decimal', 'group', 'percentSign', 'plusSign', 'minusSign', 'approximatelySign', 'exponential', 'infinity', 'nan', 'perMille'])
  number[key] = symbols[key];
number.minimumGroupingDigits = String(numbers.minimumGroupingDigits);
// The digits the locale writes when no nu keyword or option says (ar-EG's arab); latn is the default.
if (numbers.defaultNumberingSystem !== 'latn') number.defaultNumberingSystem = numbers.defaultNumberingSystem;
const decimal = numbers[`decimalFormats-numberSystem-${system}`];
const currency = numbers[`currencyFormats-numberSystem-${system}`];
number['pattern.decimal'] = decimal.standard;
number['pattern.percent'] = numbers[`percentFormats-numberSystem-${system}`].standard;
number['pattern.scientific'] = numbers[`scientificFormats-numberSystem-${system}`].standard;
number['pattern.currency'] = currency.standard;
number['pattern.currencyAlpha'] = currency['standard-alphaNextToNumber'] || currency.standard;
number['pattern.accounting'] = currency.accounting;
number['pattern.accountingAlpha'] = currency['accounting-alphaNextToNumber'] || currency.accounting;
const misc = numbers[`miscPatterns-numberSystem-${system}`];
number['pattern.range'] = misc.range;
number['pattern.approximately'] = misc.approximately;
// Compact patterns: compact.<short|long|currency>.<magnitude>.<plural category>.
const compact = (name, table) => {
  for (const [key, pattern] of Object.entries(table || {})) {
    const match = /^(\d+)-count-(\w+)$/.exec(key);
    if (match) number[`compact.${name}.${match[1]}.${match[2]}`] = pattern;
  }
};
compact('short', decimal.short && decimal.short.decimalFormat);
compact('long', decimal.long && decimal.long.decimalFormat);
compact('currency', currency.short && currency.short.standard);
const currencies = main('cldr-numbers-full', 'currencies.json').numbers.currencies;
for (const [code, names] of Object.entries(currencies)) {
  if (names.symbol && names.symbol !== code) number[`currency.${code}.symbol`] = names.symbol;
  if (names['symbol-alt-narrow'] && names['symbol-alt-narrow'] !== (names.symbol || code)) number[`currency.${code}.narrow`] = names['symbol-alt-narrow'];
  if (names.displayName) number[`currency.${code}.name`] = names.displayName;
  for (const [key, name] of Object.entries(names)) {
    const match = /^displayName-count-(\w+)$/.exec(key);
    if (match) number[`currency.${code}.name.${match[1]}`] = name;
  }
}

// Plural rules: plural.<cardinal|ordinal>.<category>, the CLDR rule without its samples.
const plural = {};
const language = locale.split('-')[0];
for (const [type, file, table] of [['cardinal', 'plurals.json', 'plurals-type-cardinal'], ['ordinal', 'ordinals.json', 'plurals-type-ordinal']]) {
  const rules = read('cldr-core', `supplemental/${file}`).supplemental[table];
  const own = rules[locale] || rules[language] || {};
  for (const [key, rule] of Object.entries(own)) {
    const category = key.replace('pluralRule-count-', '');
    plural[`${type}.${category}`] = rule.split('@')[0].trim();
  }
}
// Plural ranges: plural.range.<start category>.<end category>, the range's category; a pair it does
// not list is "other", as in ICU.
const ranges = read('cldr-core', 'supplemental/pluralRanges.json').supplemental.plurals;
for (const [key, category] of Object.entries(ranges[locale] || ranges[language] || {})) {
  const match = /^pluralRange-start-(\w+)-end-(\w+)$/.exec(key);
  if (match) plural[`range.${match[1]}.${match[2]}`] = category;
}

// Unit patterns for Intl.NumberFormat's unit style: unit.<long|short|narrow>.<unit>.<category>, the
// unit's perUnitPattern as .per, and each width's compoundUnitPattern as unit.<width>.per. Only
// the units ECMA-402 sanctions (6.6.2), and the X-per-Y units CLDR has whole.
const sanctioned = new Set(['acre', 'bit', 'byte', 'celsius', 'centimeter', 'day', 'degree', 'fahrenheit', 'fluid-ounce', 'foot', 'gallon',
  'gigabit', 'gigabyte', 'gram', 'hectare', 'hour', 'inch', 'kilobit', 'kilobyte', 'kilogram', 'kilometer', 'liter', 'megabit', 'megabyte',
  'meter', 'microsecond', 'mile', 'mile-scandinavian', 'milliliter', 'millimeter', 'millisecond', 'minute', 'month', 'nanosecond', 'ounce',
  'percent', 'petabyte', 'pound', 'second', 'stone', 'terabit', 'terabyte', 'week', 'yard', 'year']);
const unit = {};
const units = main('cldr-units-full', 'units.json').units;
for (const width of ['long', 'short', 'narrow']) {
  const table = units[width];
  if (table.per && table.per.compoundUnitPattern) unit[`${width}.per`] = table.per.compoundUnitPattern;
  for (const [key, entry] of Object.entries(table)) {
    // A CLDR unit's key is its category, then its identifier: "length-kilometer", "speed-kilometer-per-hour".
    const id = key.replace(/^[a-z]+-/, '');
    const parts = id.split('-per-');
    if (!(sanctioned.has(id) || (parts.length === 2 && sanctioned.has(parts[0]) && sanctioned.has(parts[1])))) continue;
    for (const [field, pattern] of Object.entries(entry)) {
      const match = /^unitPattern-count-(\w+)$/.exec(field);
      if (match) unit[`${width}.${id}.${match[1]}`] = pattern;
      if (field === 'perUnitPattern') unit[`${width}.${id}.per`] = pattern;
    }
  }
}

// The digital duration pattern for Intl.DurationFormat (unit.duration.hms, "h:mm:ss"): its
// separators, and whether hours take two digits.
if (units['durationUnit-type-hms']) unit['duration.hms'] = units['durationUnit-type-hms'].durationUnitPattern;

// Gregorian calendar data for Intl.DateTimeFormat: date.month.<format|stand-alone>.<width>.<1-12>,
// date.day.<context>.<width>.<sun-sat>, date.dayPeriod.<context>.<width>.<am|pm|noon|...>,
// date.era.<eraNames|eraAbbr|eraNarrow>.<0|1>, the styles' patterns (date.dateFormat.<style>,
// timeFormat, dateTimeFormat), the skeletons' patterns (date.skeleton.<skeleton>), interval
// patterns (date.interval.<skeleton>.<greatest field>, date.interval.fallback), the GMT formats,
// and the hour cycle the locale's region prefers (date.hourCycle: h, H, K or k).
// A calendar's data from CLDR, keyed as above; eras keyed by eras (an era's index to the key). A
// pattern CLDR gives with a numbering system for a field ({_value, _numbers}) is its _value: the
// engine writes the fields in the DateTimeFormat's numbering system.
const flatten = (calendar, eras = (index) => index) => {
  const out = {};
  const pattern = (value) => (typeof value === 'object' ? value._value : value);
  for (const [field, table] of [['month', calendar.months], ['day', calendar.days], ['dayPeriod', calendar.dayPeriods]])
    for (const [context, widths] of Object.entries(table ?? {}))
      for (const [width, names] of Object.entries(widths))
        for (const [key, name] of Object.entries(names)) if (!key.includes('-alt-')) out[`${field}.${context}.${width}.${key}`] = name;
  for (const [width, names] of Object.entries(calendar.eras ?? {}))
    for (const [key, name] of Object.entries(names)) if (!key.includes('-alt-') && eras(key) !== undefined) out[`era.${width}.${eras(key)}`] = name;
  // The styles: date.dateFormat.<style>, timeFormat, their skeletons (dateSkeleton, timeSkeleton),
  // and the patterns joining a date and a time: dateTimeFormat.<style> for a skeleton's parts,
  // dateTimeAtTime.<style> for dateStyle with timeStyle.
  for (const style of ['full', 'long', 'medium', 'short']) {
    out[`dateFormat.${style}`] = pattern(calendar.dateFormats[style]);
    out[`timeFormat.${style}`] = pattern(calendar.timeFormats[style]);
    out[`dateSkeleton.${style}`] = pattern(calendar.dateSkeletons[style]);
    out[`timeSkeleton.${style}`] = pattern(calendar.timeSkeletons[style]);
    out[`dateTimeFormat.${style}`] = calendar.dateTimeFormats[style];
    out[`dateTimeAtTime.${style}`] = (calendar['dateTimeFormats-atTime'] || {}).standard?.[style] || calendar.dateTimeFormats[style];
  }
  // date.skeletons and date.intervals list the skeletons, space-separated, since a key is looked
  // up, never enumerated.
  const skeletons = Object.keys(calendar.dateTimeFormats.availableFormats).filter((skeleton) => !skeleton.includes('-'));
  for (const skeleton of skeletons) out[`skeleton.${skeleton}`] = calendar.dateTimeFormats.availableFormats[skeleton];
  out.skeletons = skeletons.join(' ');
  const intervals = [];
  for (const [skeleton, fields] of Object.entries(calendar.dateTimeFormats.intervalFormats)) {
    if (skeleton === 'intervalFormatFallback') out['interval.fallback'] = fields;
    else if (!skeleton.includes('-')) {
      intervals.push(skeleton);
      for (const [field, pattern] of Object.entries(fields)) if (!field.includes('-')) out[`interval.${skeleton}.${field}`] = pattern;
    }
  }
  out.intervals = intervals.join(' ');
  // The lunisolar calendars' leap month patterns (monthPattern.<context>.<width>.leap, {0} the
  // month's name or number) and the names of the 60 years of the cycle (cyclic.<width>.<1-60>).
  for (const [context, widths] of Object.entries(calendar.monthPatterns ?? {}))
    for (const [width, patterns] of Object.entries(widths)) if (patterns.leap) out[`monthPattern.${context}.${width}.leap`] = patterns.leap;
  for (const [width, names] of Object.entries(calendar.cyclicNameSets?.years?.format ?? {}))
    for (const [key, name] of Object.entries(names)) out[`cyclic.${width}.${key}`] = name;
  return out;
};
const date = {};
const gregorian = main('cldr-dates-full', 'ca-gregorian.json').dates.calendars.gregorian;
Object.assign(date, flatten(gregorian));
// The other calendars' data, as date.cal.<calendar>.<key> for each key where the calendar differs
// from its parent: date.cal.<calendar>.parent names it (CLDR's generic calendar or a calendar
// before it), and a calendar without one has the Gregorian keys above as its parent. The engine
// looks a key up along that chain. Each calendar's parent is the one it differs from least. A
// calendar's eras are keyed by Temporal's era codes; the Japanese calendar's ce and bce are the
// Gregorian era names. The islamic calendars share CLDR's islamic data. Of the cyclic year names,
// only the abbreviated ones are kept: the engine writes the yearName part with them.
const calendars = [
  ['dates', 'generic', {}], ['cal-buddhist', 'buddhist', { 0: 'be' }], ['cal-chinese', 'chinese', {}], ['cal-coptic', 'coptic', { 1: 'am' }],
  ['cal-dangi', 'dangi', {}], ['cal-ethiopic', 'ethiopic', { 0: 'aa', 1: 'am' }], ['cal-ethiopic', 'ethiopic-amete-alem', { 0: 'aa' }, 'ethioaa'],
  ['cal-hebrew', 'hebrew', { 0: 'am' }], ['cal-indian', 'indian', { 0: 'shaka' }], ['cal-islamic', 'islamic', { 0: 'ah', 1: 'bh' }],
  ['cal-japanese', 'japanese', { 232: 'meiji', 233: 'taisho', 234: 'showa', 235: 'heisei', 236: 'reiwa' }],
  ['cal-persian', 'persian', { 0: 'ap' }], ['cal-roc', 'roc', { 0: 'broc', 1: 'roc' }],
];
const kept = {};
const resolve = (name, key) => (name ? kept[name].own[key] ?? resolve(kept[name].parent, key) : date[key]);
for (const [pkg, type, eras, name = type] of calendars) {
  const all = flatten(main(`cldr-${pkg}-full`, `ca-${type}.json`).dates.calendars[type], (index) => (type === 'generic' ? index : eras[index]));
  if (type === 'japanese')
    for (const [width, names] of Object.entries(gregorian.eras)) Object.assign(all, { [`era.${width}.bce`]: names[0], [`era.${width}.ce`]: names[1] });
  for (const key of Object.keys(all)) if (key.startsWith('cyclic.') && !key.startsWith('cyclic.abbreviated.')) delete all[key];
  let best;
  for (const parent of [undefined, ...Object.keys(kept)]) {
    const own = Object.fromEntries(Object.entries(all).filter(([key, value]) => resolve(parent, key) !== value));
    if (!best || Object.keys(own).length < Object.keys(best.own).length) best = { parent, own };
  }
  kept[name] = best;
  if (best.parent) date[`cal.${name}.parent`] = best.parent;
  for (const [key, value] of Object.entries(best.own)) date[`cal.${name}.${key}`] = value;
}
const zones = main('cldr-dates-full', 'timeZoneNames.json').dates.timeZoneNames;
for (const key of ['hourFormat', 'gmtFormat', 'gmtZeroFormat']) date[key] = zones[key];
const utc = (zones.zone?.Etc?.UTC) || {};
if (utc.short?.standard) date['utc.short'] = utc.short.standard;
if (utc.long?.standard) date['utc.long'] = utc.long.standard;
// The names of the zones (date.zone.<metazone>.<long|short>.<generic|standard|daylight>, by the
// metazone an intl.timeZone reply names) and a zone's own where CLDR gives one
// (date.zone.<zone>.<width>.<type>, Europe/London's British Summer Time). The built-in "en" leaves
// them out: the engine asks the host for them (intl.localeData) only when a format shows a name.
if (mode !== '--c') {
  for (const [metazone, widths] of Object.entries(zones.metazone ?? {}))
    for (const [width, types] of Object.entries(widths)) for (const [type, text] of Object.entries(types)) date[`zone.${metazone}.${width}.${type}`] = text;
  const walk = (node, prefix) => {
    for (const [key, value] of Object.entries(node)) {
      if (value._type === 'zone' || value.long || value.short) {
        for (const width of ['long', 'short'])
          for (const [type, text] of Object.entries(value[width] ?? {})) date[`zone.${prefix}${key}.${width}.${type}`] = text;
      } else if (typeof value === 'object' && !key.startsWith('_')) walk(value, `${prefix}${key}/`);
    }
  };
  walk(zones.zone ?? {}, '');
}
// The day periods 'B' picks from: date.dayPeriodRules, "name@minute" or "name@from-before" in
// minutes after midnight, space-separated.
const periods = read('cldr-core', 'supplemental/dayPeriods.json').supplemental.dayPeriodRuleSet;
const minutes = (clock) => { const [h, m] = clock.split(':').map(Number); return h * 60 + m; };
date.dayPeriodRules = Object.entries(periods[locale] || periods[language] || periods.en)
  .map(([name, rule]) => rule._at ? `${name}@${minutes(rule._at)}` : `${name}@${minutes(rule._from)}-${minutes(rule._before)}`).join(' ');
// The hour cycles of the locale's region: preferred (date.hourCycle), and the first 12-hour and
// 24-hour ones it allows (hourCycle12, hourCycle24): h, H, K or k.
const likely = read('cldr-core', 'supplemental/likelySubtags.json').supplemental.likelySubtags;
const region = (locale.split('-').find((part) => /^[A-Z]{2}$|^\d{3}$/.test(part))) || (likely[language] || 'und-001').split('-').pop();
const hours = read('cldr-core', 'supplemental/timeData.json').supplemental.timeData;
const time = hours[region] || hours['001'];
const allowed = time._allowed.split(' ');
date.hourCycle = time._preferred;
date.hourCycle12 = allowed.find((cycle) => cycle === 'h' || cycle === 'K') || 'h';
date.hourCycle24 = allowed.find((cycle) => cycle === 'H' || cycle === 'k') || 'H';
// CLDR puts U+202F NARROW NO-BREAK SPACE before AM and PM; browsers and Node write a space there,
// which is what programs compare against.
for (const [key, value] of Object.entries(date)) date[key] = value.replaceAll('\u202f', ' ');

// List patterns for Intl.ListFormat: list.<conjunction|disjunction|unit>.<long|short|narrow>.
// <start|middle|end|2>, each with {0} and {1}.
const list = {};
const lists = main('cldr-misc-full', 'listPatterns.json').listPatterns;
for (const [type, name] of [['conjunction', 'standard'], ['disjunction', 'or'], ['unit', 'unit']])
  for (const [style, suffix] of [['long', ''], ['short', '-short'], ['narrow', '-narrow']])
    for (const [part, pattern] of Object.entries(lists[`listPattern-type-${name}${suffix}`] || {})) list[`${type}.${style}.${part}`] = pattern;

// Relative times for Intl.RelativeTimeFormat: relative.<unit>.<long|short|narrow>.<-2..2>, the
// words for nearby values ("yesterday"), and relative.<unit>.<width>.<future|past>.<category>,
// each with {0}.
const relative = {};
const fields = main('cldr-dates-full', 'dateFields.json').dates.fields;
for (const name of ['year', 'quarter', 'month', 'week', 'day', 'hour', 'minute', 'second'])
  for (const [style, suffix] of [['long', ''], ['short', '-short'], ['narrow', '-narrow']]) {
    const field = fields[`${name}${suffix}`] || {};
    for (const [key, value] of Object.entries(field)) {
      const near = /^relative-type-(-?\d)$/.exec(key);
      if (near) relative[`${name}.${style}.${near[1]}`] = value;
      const time = /^relativeTime-type-(future|past)$/.exec(key);
      if (time)
        for (const [count, pattern] of Object.entries(value)) relative[`${name}.${style}.${time[1]}.${count.replace('relativeTimePattern-count-', '')}`] = pattern;
    }
  }

// Display names for Intl.DisplayNames: names.<language|region|script>.<code>, with .short for
// CLDR's short alternative; names.variant.<CODE>; names.calendar.<BCP 47 type>;
// names.field.<dateTimeField>.<long|short|narrow>; and the patterns that join a language and its
// qualifiers (names.pattern, "{0} ({1})") and the qualifiers (names.separator, "{0}, {1}").
const names = {};
// A locale CLDR names nothing in (gv has no scripts.json) has no names of that kind.
const display = (file, table) =>
  fs.existsSync(path.join(cldr, 'cldr-localenames-full', 'main', locale, file)) ? main('cldr-localenames-full', file).localeDisplayNames[table] ?? {} : {};
for (const [type, file, table] of [['language', 'languages.json', 'languages'], ['region', 'territories.json', 'territories'],
  ['script', 'scripts.json', 'scripts'], ['variant', 'variants.json', 'variants']])
  for (const [code, name] of Object.entries(display(file, table))) {
    const [base, alt] = code.split('-alt-');
    if (!alt) names[`${type}.${base}`] = name;
    else if (alt === 'short') names[`${type}.${base}.short`] = name;
  }
const calendarTypes = { gregorian: 'gregory', 'ethiopic-amete-alem': 'ethioaa' };
for (const [type, name] of Object.entries(display('localeDisplayNames.json', 'types').calendar ?? {}))
  if (!type.includes('-alt-')) names[`calendar.${calendarTypes[type] || type}`] = name;
for (const [field, cldrField] of [['era', 'era'], ['year', 'year'], ['quarter', 'quarter'], ['month', 'month'], ['weekOfYear', 'week'],
  ['weekday', 'weekday'], ['day', 'day'], ['dayPeriod', 'dayperiod'], ['hour', 'hour'], ['minute', 'minute'], ['second', 'second'],
  ['timeZoneName', 'zone']])
  for (const [style, suffix] of [['long', ''], ['short', '-short'], ['narrow', '-narrow']]) {
    const name = (fields[`${cldrField}${suffix}`] || fields[cldrField] || {}).displayName;
    if (name) names[`field.${field}.${style}`] = name;
  }
const patterns = display('localeDisplayNames.json', 'localeDisplayPattern');
if (patterns.localePattern) names.pattern = patterns.localePattern;
if (patterns.localeSeparator) names.separator = patterns.localeSeparator;

const data = { locale, number, plural, unit, date, list, relative, names };
if (mode !== '--c') {
  fs.writeSync(1, JSON.stringify(data, null, 1) + '\n');
  process.exit(0);
}

// The C form: one sorted table of section.key and its UTF-8 value, and the supplemental tables.
const quote = (text) => '"' + [...Buffer.from(text, 'utf8')].map((b) => (b >= 0x20 && b < 0x7f && b !== 0x22 && b !== 0x5c ? String.fromCharCode(b) : '\\' + b.toString(8).padStart(3, '0'))).join('') + '"';
const entries = [];
for (const [section, values] of Object.entries(data)) {
  if (typeof values !== 'object') continue;
  for (const [key, value] of Object.entries(values)) entries.push([`${section}.${key}`, value]);
}
entries.sort((a, b) => (a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0));
const lines = [`/* Generated by tools/intl-locale-data.mjs from CLDR 48's JSON (${locale}); do not edit. */`];
lines.push('static const ta_intl_alias ta_intl_en_data[] = {');
for (const [key, value] of entries) lines.push(`    {${quote(key)}, ${quote(value)}},`);
lines.push('};');
// ISO 4217 minor digits where they are not 2 (CLDR's currencyData fractions).
const fractions = read('cldr-core', 'supplemental/currencyData.json').supplemental.currencyData.fractions;
lines.push('/* Currencies whose minor unit is not 2 digits. */');
lines.push('static const ta_intl_alias ta_intl_currency_digits_table[] = {');
for (const [code, info] of Object.entries(fractions).sort()) if (code !== 'DEFAULT' && info._digits !== '2') lines.push(`    {${quote(code)}, ${quote(info._digits)}},`);
lines.push('};');
process.stdout.write(lines.join('\n') + '\n');
