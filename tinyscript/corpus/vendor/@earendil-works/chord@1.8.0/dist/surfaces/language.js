// A language and rendering in it (decision "Messages and languages in the app kit" (1), (3), refined in the build): a
// `Language` is a locale with its text direction, the host's composed catalogs and where fallbacks are reported. A
// render is synchronous, and while one runs its language is the current one: a message function's own `formatTime` or a
// plain `t(...)` it calls renders in it. Outside a render there is no current language (a server, a test, a log line):
// `t` renders the first catalog. No module-wide setting (the current language exists only while a render runs): one
// process runs many hosts, and a server renders per recipient.
import { canonicalLocale } from "./translations.js";
/** The language `locale` (canonical) with the host's `translations`; `report` gets every report as it happens. */
export function createLanguage(locale, translations, report) {
    return { locale, dir: directionOf(locale), chain: chainOf(locale), translations, report };
}
/** The language of the render under way; `undefined` outside one. */
let rendering;
/** Runs `render` with `language` as the current language (synchronous: the language is gone when it returns). */
export function inLanguage(language, render) {
    const outer = rendering;
    rendering = language;
    try {
        return render();
    }
    finally {
        rendering = outer;
    }
}
/** The current language: the render under way's, `undefined` outside one. */
export function currentLanguage() {
    return rendering;
}
/**
 * The locale to use: the user's `pick` when a catalog offers it (or its base), else the first of the device's
 * `preferred` some catalog offers, else English (the source of truth) when offered, else the first offered, else `en`.
 */
export function resolveLocale(pick, preferred, offered) {
    return (matchLocale(pick === null ? [] : [pick], offered) ??
        matchLocale(preferred, offered) ??
        (offered.includes("en") ? "en" : (offered[0] ?? "en")));
}
/**
 * The first of `preferred` that `offered` (canonical tags) has: itself, one of its bases (`de-CH` for `de-CH-1996`, then
 * `de`), or another of its language (`de-DE` for `de-AT`); `undefined` when none matches. Invalid tags are skipped
 * (the device's list is the platform's data).
 */
export function matchLocale(preferred, offered) {
    for (const wanted of preferred) {
        const locale = canonicalLocale(wanted);
        if (locale === undefined)
            continue;
        const exact = chainOf(locale).find((each) => offered.includes(each));
        if (exact !== undefined)
            return exact;
        const language = baseLanguage(locale);
        const related = offered.find((each) => baseLanguage(each) === language);
        if (related !== undefined)
            return related;
    }
    return undefined;
}
/** `locale` and its bases, longest first: `zh-Hant-TW`, `zh-Hant`, `zh`. */
function chainOf(locale) {
    const parts = locale.split("-");
    return parts.map((_, index) => parts.slice(0, parts.length - index).join("-"));
}
/** The language subtag of a canonical tag (`pt` of `pt-BR`). */
function baseLanguage(locale) {
    return locale.split("-")[0];
}
/** The scripts written right to left (ISO 15924), as `Intl.Locale` maximizes a tag's script. */
const RTL_SCRIPTS = new Set(["Adlm", "Arab", "Hebr", "Mand", "Nkoo", "Rohg", "Samr", "Syrc", "Thaa", "Yezi"]);
/** The text direction of `locale`: right to left when its likely script is (Arabic for `ar`, `ur`, `fa`). */
function directionOf(locale) {
    const script = new Intl.Locale(locale).maximize().script;
    return script !== undefined && RTL_SCRIPTS.has(script) ? "rtl" : "ltr";
}
//# sourceMappingURL=language.js.map