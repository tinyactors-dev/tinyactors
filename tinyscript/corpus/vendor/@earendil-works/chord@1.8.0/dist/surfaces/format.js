// Dates, times and numbers in the viewer's locale (decision "Messages and languages in the app kit" (1)): `Intl` with
// the current language's locale, so a message function's `formatTime(at)` follows the language it renders in. Outside a
// render the platform's default locale applies. A formatter costs far more than a format (about 34 µs against 1 µs), so
// a language keeps one per options object (ERNDL-1320): callers declare their options once, as a constant.
import { currentLanguage } from "./language.js";
/** `formatTime`'s default: hours and minutes. */
const TIME = { timeStyle: "short" };
/** A time (a `Date`, milliseconds, or an ISO string as messages carry it) in the current locale; `14:05` by default. */
export function formatTime(at, options = TIME) {
    const language = currentLanguage();
    // Outside a render nothing is kept: no hot path, and the platform's default locale can change (a browser's).
    const format = language === undefined
        ? new Intl.DateTimeFormat(undefined, options)
        : kept(formattersOf(language).times, Intl.DateTimeFormat, language.locale, options);
    return format.format(new Date(at));
}
/** `formatNumber`'s default: the locale's own. */
const NUMBER = {};
/** A number in the current locale (`1.234,5` in German). */
export function formatNumber(value, options = NUMBER) {
    const language = currentLanguage();
    const format = language === undefined
        ? new Intl.NumberFormat(undefined, options)
        : kept(formattersOf(language).numbers, Intl.NumberFormat, language.locale, options);
    return format.format(value);
}
/** The formatters of each language, kept as long as it is. */
const FORMATTERS = new WeakMap();
/** `language`'s formatters. */
function formattersOf(language) {
    let formatters = FORMATTERS.get(language);
    if (formatters === undefined) {
        formatters = { times: new WeakMap(), numbers: new WeakMap() };
        FORMATTERS.set(language, formatters);
    }
    return formatters;
}
/** The formatter of `made` for `options`, made with `Format` in `locale` at its first use. */
function kept(made, Format, locale, options) {
    let format = made.get(options);
    if (format === undefined) {
        format = new Format(locale, options);
        made.set(options, format);
    }
    return format;
}
//# sourceMappingURL=format.js.map