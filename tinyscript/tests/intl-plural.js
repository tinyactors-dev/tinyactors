// Intl.PluralRules with the built-in "en" data (ECMA-402 17): cardinal and ordinal categories,
// digit options, selectRange and resolvedOptions. Each expected category is ICU's (Node 26,
// CLDR 48). Returns 0, or the number of the first check that failed.
const cases = [
  [0, "other", "other"], [1, "one", "one"], [2, "other", "two"], [3, "other", "few"], [4, "other", "other"],
  [11, "other", "other"], [12, "other", "other"], [13, "other", "other"], [21, "other", "one"], [22, "other", "two"],
  [23, "other", "few"], [101, "other", "one"], [111, "other", "other"], [1.5, "other", "other"], ["1.0", "one", "one"],
];

function throws(kind, run) {
  try { run(); } catch (error) { return error instanceof kind; }
  return false;
}

export function main() {
  const cardinal = new Intl.PluralRules("en"), ordinal = new Intl.PluralRules("en", { type: "ordinal" });
  for (const [value, one, other] of cases)
    if (cardinal.select(value) !== one || ordinal.select(value) !== other) return 1;
  if (new Intl.PluralRules("en", { minimumFractionDigits: 1 }).select(1) !== "other") return 2;
  if (new Intl.PluralRules("en", { maximumSignificantDigits: 1 }).select(1.2) !== "one") return 3;
  const resolved = ordinal.resolvedOptions();
  if (Object.keys(resolved).join() !== "locale,type,notation,minimumIntegerDigits,minimumFractionDigits,maximumFractionDigits," +
      "pluralCategories,roundingIncrement,roundingMode,roundingPriority,trailingZeroDisplay")
    return 4;
  if (resolved.pluralCategories.join() !== "one,two,few,other" || cardinal.resolvedOptions().pluralCategories.join() !== "one,other") return 5;
  if (cardinal.selectRange(1, 2) !== "other" || ordinal.selectRange(1, 3) !== "other" || cardinal.selectRange(1, 1) !== "other") return 6;
  if (Object.prototype.toString.call(cardinal) !== "[object Intl.PluralRules]" || Intl.PluralRules.supportedLocalesOf("en-US").join() !== "en-US")
    return 7;
  if (!throws(TypeError, () => Intl.PluralRules()) || !throws(RangeError, () => new Intl.PluralRules("en", { type: "x" })) ||
      !throws(TypeError, () => cardinal.selectRange(1)) || !throws(RangeError, () => cardinal.selectRange(NaN, 1)) ||
      !throws(TypeError, () => cardinal.select.call({}, 1)))
    return 8;
  const compact = new Intl.PluralRules("en", { notation: "compact", compactDisplay: "long" }).resolvedOptions();
  if (compact.compactDisplay !== "long" || "compactDisplay" in new Intl.PluralRules("en", { compactDisplay: "long" }).resolvedOptions()) return 9;
  return 0;
}
