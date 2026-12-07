// Intl.Collator over CLDR's root collation (ECMA-402 10): accents, case, expansions, numeric
// order, caseFirst, sensitivity, ignorePunctuation and resolvedOptions. Each expected order is
// ICU's (Node 26, CLDR 48). Returns 0, or the number of the first check that failed.
const words = ["b", "a", "A", "á", "ä", "ae", "æ", "ß", "ss", "10", "9", "a10", "a2", "-a", "résumé", "resume", "Resume", "ø", "o", "p",
  "Zebra", "zebra", "Ω", "ω", "я", "ł", "l", "m", "đ", "ð", "d"];
const orders = [
  [{}, "-a,10,9,a,A,á,ä,a10,a2,ae,æ,b,d,đ,ð,l,ł,m,o,ø,p,resume,Resume,résumé,ss,ß,zebra,Zebra,ω,Ω,я"],
  [{ numeric: true }, "-a,9,10,a,A,á,ä,a2,a10,ae,æ,b,d,đ,ð,l,ł,m,o,ø,p,resume,Resume,résumé,ss,ß,zebra,Zebra,ω,Ω,я"],
  [{ caseFirst: "upper" }, "-a,10,9,A,a,á,ä,a10,a2,ae,æ,b,d,đ,ð,l,ł,m,o,ø,p,Resume,resume,résumé,ss,ß,Zebra,zebra,Ω,ω,я"],
  [{ ignorePunctuation: true }, "10,9,-a,a,A,á,ä,a10,a2,ae,æ,b,d,đ,ð,l,ł,m,o,ø,p,resume,Resume,résumé,ss,ß,zebra,Zebra,ω,Ω,я"],
];
const sensitivities = "0,0,-1,0,0 -1,0,-1,1,1 0,-1,-1,-1,0 -1,-1,-1,1,1";

function throws(kind, run) {
  try { run(); } catch (error) { return error instanceof kind; }
  return false;
}

export function main() {
  for (const [options, expected] of orders) {
    const collator = new Intl.Collator("en", options);
    if ([...words].sort((a, b) => collator.compare(a, b) || (a < b ? -1 : a > b ? 1 : 0)).join() !== expected) return 1;
  }
  const seen = ["base", "accent", "case", "variant"].map((sensitivity) => {
    const k = new Intl.Collator("en", { sensitivity });
    return [k.compare("a", "á"), k.compare("a", "A"), k.compare("a", "b"), k.compare("résumé", "Resume"), k.compare("ß", "ss")].join();
  });
  if (seen.join(" ") !== sensitivities) return 2;
  if (JSON.stringify(new Intl.Collator("en").resolvedOptions()) !==
      '{"locale":"en","usage":"sort","sensitivity":"variant","ignorePunctuation":false,"collation":"default","numeric":false,"caseFirst":"false"}')
    return 3;
  const search = new Intl.Collator("en-u-kn-kf-upper", { usage: "search" }).resolvedOptions();
  if (search.locale !== "en-u-kf-upper-kn" || search.numeric !== true || search.caseFirst !== "upper" || search.usage !== "search") return 4;
  const overridden = new Intl.Collator("en-u-kn", { numeric: false }).resolvedOptions(), agreed = new Intl.Collator("en-u-kf-lower", { caseFirst: "lower" });
  if (overridden.locale !== "en" || overridden.numeric !== false || agreed.resolvedOptions().locale !== "en-u-kf-lower") return 4;
  const compare = new Intl.Collator("en").compare;
  if (compare.length !== 2 || compare("a", "b") !== -1 || ["c", "a", "b"].sort(compare).join() !== "a,b,c") return 5;
  if (Intl.Collator().compare("x", "x") !== 0 || Object.prototype.toString.call(Intl.Collator()) !== "[object Intl.Collator]") return 6;
  if (Intl.Collator.supportedLocalesOf("en-GB").join() !== "en-GB" || Intl.Collator.length !== 0) return 7;
  if (!throws(RangeError, () => new Intl.Collator("en", { sensitivity: "x" })) || !throws(RangeError, () => new Intl.Collator("en", { usage: "x" })))
    return 8;
  // A collation the locale's language has, from the u extension's co or the option, which wins and
  // drops the keyword when they differ; any other is "default".
  const collation = (locale, options) => { const r = new Intl.Collator(locale, options).resolvedOptions(); return r.locale + "/" + r.collation; };
  if (collation("en", { collation: "emoji" }) !== "en/emoji" || collation("en-u-co-eor") !== "en-u-co-eor/eor" ||
      collation("en-u-co-phonebk") !== "en/default" || collation("en-u-co-eor-kn", { collation: "emoji" }) !== "en-u-kn/emoji") return 9;
  if (Intl.supportedValuesOf("collation").join() !== "compat,dict,emoji,eor,phonebk,phonetic,pinyin,searchjl,stroke,trad,unihan,zhuyin") return 10;
  return 0;
}
