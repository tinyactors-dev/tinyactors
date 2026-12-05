/// <reference lib="dom" />
// The page's language (decision "Messages and languages in the app kit" (3)): the active language followed from the
// browser's `navigator.languages`, the user's `LocaleChoice` and the catalogs, written as `lang` and `dir` on the root
// element (right to left through the app's logical CSS properties). Components re-render through `useMessages`; nothing
// reloads.
import { followActiveLanguage } from "../surfaces/index.js";
/** Follows the language on `host` and writes it on the root element until the returned stop; `report` gets reports. */
export async function followLanguage(host, report, context) {
    const root = document.documentElement;
    const follower = await followActiveLanguage(host, navigator.languages, (language) => {
        root.lang = language.locale;
        root.dir = language.dir;
    }, report, context);
    const devicechanged = () => follower.setDevice(navigator.languages);
    addEventListener("languagechange", devicechanged);
    return () => {
        follower.stop();
        removeEventListener("languagechange", devicechanged);
    };
}
//# sourceMappingURL=language.js.map