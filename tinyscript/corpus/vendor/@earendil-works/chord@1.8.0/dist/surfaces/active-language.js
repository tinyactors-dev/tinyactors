// The active language of a client (decision "Messages and languages in the app kit" (3)): the `Translations` registry
// on the client's host (served there by the kit), the user's `LocaleChoice` (held on the server; until it binds, or
// when the app serves none, no pick) and the device's languages, combined. The host keeps it as page state
// (`hostLanguage`), where `useMessages` and `TuiScope.messages` read and follow it; each change also calls the client's
// writer (`lang` and `dir` on a page). Reports are passed on once each.
import { withAbortSignal } from "../context/index.js";
import { followValue } from "../state/internal.js";
import { createLanguage, resolveLocale } from "./language.js";
import { LocaleChoice } from "./locale-choice.js";
import { pageState } from "./page-state.js";
import { NO_TRANSLATIONS, Translations } from "./translations.js";
/**
 * Follows the active language on `host` for the device's `preferred` languages: sets the host's language (and calls
 * `changed` with it) at once and at every change of the registry, the user's pick or the device's languages that
 * changes the locale or the catalogs, until `stop`. `report` gets each distinct report once.
 */
export async function followActiveLanguage(host, preferred, changed, report, context) {
    const abort = new AbortController();
    const ctx = withAbortSignal(abort.signal, context);
    const state = hostLanguage(host);
    const once = reportOnce(report);
    let translations = NO_TRANSLATIONS;
    let pick = null;
    let device = preferred;
    const update = () => {
        const locale = resolveLocale(pick, device, translations.locales);
        const current = state.read();
        if (current?.locale === locale && current.translations === translations)
            return;
        const language = createLanguage(locale, translations, once);
        state.set(language);
        changed(language);
    };
    update();
    await followValue(await host.registry(Translations, ctx), (value) => {
        translations = value;
        update();
    }, ctx);
    const choice = host.hold(LocaleChoice, {}, ctx);
    followValue(choice.pick, (value) => {
        pick = value;
        update();
    }, ctx).catch(() => {
        // The hold ended (the follower stopped) before its first value, or `changed` threw on it (its watch stopped).
    });
    return {
        setDevice: (next) => {
            device = next;
            update();
        },
        stop: () => {
            abort.abort();
            choice.release();
        },
    };
}
/** The page state key of a host's language. */
const LANGUAGE = "chord.language";
/** `host`'s active language, kept as its page state: `undefined` until a follower sets it (then `t` renders the first catalog). */
export function hostLanguage(host) {
    return pageState(host, LANGUAGE, undefined);
}
/** `report`, called once per distinct report (by kind, namespace, locale and key). */
function reportOnce(report) {
    const seen = new Set();
    return (each) => {
        const id = `${each.kind}|${each.namespace}|${each.kind === "unknown" ? "" : each.locale}|${each.key}`;
        if (seen.has(id))
            return;
        seen.add(id);
        report(each);
    };
}
//# sourceMappingURL=active-language.js.map