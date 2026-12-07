// Intl.NumberFormat with the built-in "en" data (ECMA-402 15): styles, notations, digit options,
// rounding modes and priorities, signs, grouping, formatToParts, formatRange and resolvedOptions.
// Each expected string is ICU's (Node 26, CLDR 48). Returns 0, or the number of the first check
// that failed.
const cases = [
  [{}, 1234567.891, "1,234,567.891"], [{ style: "percent" }, 0.256, "26%"],
  [{ style: "currency", currency: "USD" }, -1234.5, "-$1,234.50"],
  [{ style: "currency", currency: "EUR", currencyDisplay: "name" }, 1, "1.00 euros"],
  [{ style: "currency", currency: "JPY", currencyDisplay: "code" }, 1234.5, "JPY\u00a01,235"],
  [{ style: "currency", currency: "USD", currencySign: "accounting" }, -5, "($5.00)"],
  [{ notation: "compact" }, 1234567, "1.2M"], [{ notation: "compact" }, 999999, "1M"],
  [{ notation: "compact", compactDisplay: "long" }, 2500000000, "2.5 billion"],
  [{ style: "currency", currency: "USD", notation: "compact" }, 1234567, "$1.2M"],
  [{ notation: "scientific" }, 123456, "1.235E5"], [{ notation: "engineering" }, 0.000123456, "123.456E-6"],
  [{ maximumSignificantDigits: 3 }, 9.999, "10"], [{ minimumFractionDigits: 2 }, 5, "5.00"],
  [{ signDisplay: "exceptZero" }, 0, "0"], [{ signDisplay: "exceptZero" }, -0.0001, "0"], [{ signDisplay: "always" }, 3, "+3"],
  [{ signDisplay: "negative" }, -0, "0"], [{}, -0, "-0"], [{}, NaN, "NaN"], [{}, -Infinity, "-∞"],
  [{}, 12345678901234567890n, "12,345,678,901,234,567,890"], [{}, "1.23456789012345678901", "1.235"],
  [{ roundingIncrement: 5, maximumFractionDigits: 2, minimumFractionDigits: 2 }, 1.234, "1.25"],
  [{ useGrouping: false }, 12345, "12345"], [{ roundingMode: "floor", maximumFractionDigits: 0 }, -1.5, "-2"],
  [{ roundingMode: "halfEven", maximumFractionDigits: 0 }, 2.5, "2"], [{ roundingMode: "halfEven", maximumFractionDigits: 0 }, 3.5, "4"],
  [{ minimumIntegerDigits: 3 }, 7, "007"],
  [{ maximumFractionDigits: 2, minimumFractionDigits: 2, trailingZeroDisplay: "stripIfInteger" }, 3.001, "3"],
  [{ roundingPriority: "lessPrecision", maximumSignificantDigits: 2, maximumFractionDigits: 2 }, 1.234, "1.2"],
  [{ roundingPriority: "morePrecision", maximumSignificantDigits: 2, maximumFractionDigits: 2 }, 1.234, "1.23"],
  [{}, 0.000001234, "0"], [{}, 1e21, "1,000,000,000,000,000,000,000"],
  [{ style: "unit", unit: "kilometer-per-hour" }, 5, "5 km/h"], [{ style: "unit", unit: "kilometer", unitDisplay: "long" }, 1, "1 kilometer"],
  [{ style: "unit", unit: "kilometer", unitDisplay: "long" }, 2, "2 kilometers"], [{ style: "unit", unit: "celsius", unitDisplay: "narrow" }, 21, "21°C"],
  [{ style: "unit", unit: "liter-per-kilometer", unitDisplay: "long" }, 2, "2 liters per kilometer"],
  [{ style: "unit", unit: "gallon-per-week" }, 2, "2 gal/w"], [{ style: "unit", unit: "percent" }, 50, "50%"],
  [{ style: "currency", currency: "USD", currencySign: "accounting", signDisplay: "always" }, 0, "+$0.00"],
  [{ style: "currency", currency: "JPY", notation: "engineering" }, 1234.5678, "¥1.235E3"],
  [{ numberingSystem: "hanidec" }, 1020.3, "一,〇二〇.三"], [{ numberingSystem: "adlm", minimumFractionDigits: 1 }, 12, "𞥑𞥒.𞥐"],
];

function throws(kind, run) {
  try { run(); } catch (error) { return error instanceof kind; }
  return false;
}

export function main() {
  for (const [options, value, expected] of cases)
    if (new Intl.NumberFormat("en", options).format(value) !== expected) return 1;
  const format = new Intl.NumberFormat();
  if (format.format !== format.format || format.format.name !== "" || [1234, 5].map(format.format).join(";") !== "1,234;5") return 2;
  const parts = format.formatToParts(-1234.5).map((part) => part.type + ":" + part.value).join(" ");
  if (parts !== "minusSign:- integer:1 group:, integer:234 decimal:. fraction:5") return 3;
  const unit = new Intl.NumberFormat("en", { style: "unit", unit: "foot-per-hour", unitDisplay: "long" }).formatToParts(1);
  if (unit.map((part) => part.type + ":" + part.value).join("|") !== "integer:1|literal: |unit:foot per hour") return 11;
  const name = new Intl.NumberFormat("en", { style: "currency", currency: "EUR", currencyDisplay: "name" }).formatToParts(2);
  if (name.map((part) => part.type + ":" + part.value).join("|") !== "integer:2|decimal:.|fraction:00|literal: |currency:euros") return 12;
  if (format.formatRange(3, 5) !== "3–5" || format.formatRange(3, 3.0001) !== "~3") return 4;
  const range = format.formatRangeToParts(1, 2).map((part) => part.source).join();
  if (range !== "startRange,shared,endRange") return 5;
  // ICU's collapse: a unit or a middle affix of more than one code point is written once; a repeated
  // affix spaces the separator.
  const usd = new Intl.NumberFormat("en", { style: "currency", currency: "USD" }), km = new Intl.NumberFormat("en", { style: "unit", unit: "kilometer" });
  if (usd.formatRange(3, 5) !== "$3.00 – $5.00" || usd.formatRange(-5, -3) !== "-$5.00–3.00" || format.formatRange(-5, -3) !== "-5 – -3" ||
      km.formatRange(3, 5) !== "3–5 km" || km.formatRange(-3, 5) !== "-3 – 5 km" ||
      new Intl.NumberFormat("en", { style: "currency", currency: "USD", maximumFractionDigits: 0 }).formatRange(-2.9, -3.1) !== "~-$3")
    return 19;
  if (km.formatRangeToParts(3, 5).map((part) => part.source).join() !== "startRange,shared,endRange,shared,shared") return 20;
  const resolved = new Intl.NumberFormat("en-GB", { style: "currency", currency: "usd" }).resolvedOptions();
  if (Object.keys(resolved).join() !== "locale,numberingSystem,style,currency,currencyDisplay,currencySign,minimumIntegerDigits," +
      "minimumFractionDigits,maximumFractionDigits,useGrouping,notation,signDisplay,roundingIncrement,roundingMode,roundingPriority,trailingZeroDisplay")
    return 6;
  if (resolved.locale !== "en" || resolved.currency !== "USD" || resolved.maximumFractionDigits !== 2 || resolved.useGrouping !== "auto") return 7;
  if (Intl.NumberFormat.supportedLocalesOf(["en-GB", "en"]).join() !== "en-GB,en") return 8;
  if (!(Intl.NumberFormat() instanceof Intl.NumberFormat) || Object.prototype.toString.call(format) !== "[object Intl.NumberFormat]") return 9;
  if (!throws(TypeError, () => new Intl.NumberFormat("en", { style: "currency" })) ||
      !throws(RangeError, () => new Intl.NumberFormat("en", { currency: "US" })) ||
      !throws(RangeError, () => new Intl.NumberFormat("en", { maximumFractionDigits: 101 })) ||
      !throws(RangeError, () => new Intl.NumberFormat("en", { roundingIncrement: 3 })) ||
      !throws(TypeError, () => format.formatToParts.call({}, 1)) || !throws(RangeError, () => format.formatRange(NaN, 1)))
    return 10;
  if (JSON.stringify(new Intl.NumberFormat("en", { notation: "compact", compactDisplay: "long" }).formatToParts(987654321)) !==
      '[{"type":"integer","value":"988"},{"type":"literal","value":" "},{"type":"compact","value":"million"}]')
    return 11;
  // en-US is the built-in data's own locale; a u-nu keyword stays unless the option replaces it.
  if (new Intl.NumberFormat("en-US-u-nu-thai").resolvedOptions().locale !== "en-US-u-nu-thai" ||
      new Intl.NumberFormat("en-u-nu-thai", { numberingSystem: "deva" }).resolvedOptions().locale !== "en")
    return 12;
  // A missing currency is refused before the unit is read.
  if (!throws(TypeError, () => new Intl.NumberFormat("en", { style: "currency", unit: "test" }))) return 13;
  // Called without new on an instance (ChainNumberFormat, ChainDateTimeFormat): the format is the
  // instance's [[FallbackSymbol]] property, one symbol for both, and their methods unwrap it.
  for (const C of [Intl.NumberFormat, Intl.DateTimeFormat]) {
    const legacy = Object.create(C.prototype);
    if (C.call(legacy, "en") !== legacy || C.prototype.resolvedOptions.call(legacy).locale !== "en" ||
        typeof Object.getOwnPropertyDescriptor(C.prototype, "format").get.call(legacy) !== "function")
      return 14;
    const symbols = Object.getOwnPropertySymbols(legacy);
    const property = Object.getOwnPropertyDescriptor(legacy, symbols[0]);
    if (symbols.length !== 1 || symbols[0].description !== "IntlLegacyConstructedSymbol" || !(property.value instanceof C) ||
        property.writable || property.enumerable || property.configurable || Object.getOwnPropertySymbols(C.call({})).length)
      return 15;
  }
  if (Object.getOwnPropertySymbols(Intl.NumberFormat.call(Object.create(Intl.NumberFormat.prototype)))[0] !==
      Object.getOwnPropertySymbols(Intl.DateTimeFormat.call(Object.create(Intl.DateTimeFormat.prototype)))[0] ||
      !throws(TypeError, () => Intl.NumberFormat.call(Object.freeze(Object.create(Intl.NumberFormat.prototype)))))
    return 16;
  // Options given as a Proxy: read through its get trap, in the specification's order.
  const read = [];
  const options = new Proxy({ style: "percent" }, { get(target, key) { read.push(key); return target[key]; } });
  if (new Intl.NumberFormat("en", options).format(0.25) !== "25%" || read.slice(0, 3).join() !== "localeMatcher,numberingSystem,style" ||
      Intl.supportedValuesOf("unit").indexOf("kilometer") < 0 || Intl.supportedValuesOf("currency").indexOf("EUR") < 0)
    return 17;
  if (new Intl.NumberFormat("en-u-nu-arab").format(-1234.5) !== "\u061c-\u0661\u066c\u0662\u0663\u0664\u066b\u0665" ||
      new Intl.NumberFormat("en-u-nu-deva").format(1234.5) !== "\u0967,\u0968\u0969\u096a.\u096b")
    return 18;
  return 0;
}
