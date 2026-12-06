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

const data = { locale, number, plural, unit };
if (mode !== '--c') {
  process.stdout.write(JSON.stringify(data, null, 1) + '\n');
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
