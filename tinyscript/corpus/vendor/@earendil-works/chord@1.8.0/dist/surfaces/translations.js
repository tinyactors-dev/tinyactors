// Languages as contributions (decision "Messages and languages in the app kit" (2), refined in the build): the
// `Translations` registry, served on the server, pages and terminals by the kit. A contribution is a list of catalogs,
// `{ namespace, locale, messages, override?, declaration? }`: a plugin contributes its own catalogs (`t.translations`)
// from each facet that renders, a translation plugin its catalogs for other plugins. The composed index has one catalog
// per namespace and locale: the first by plugin name wins and the other is reported, except that `override: true` wins
// over a catalog without it. Each namespace's declaration (`defineMessages`' first entry carries it) is kept apart too,
// so a message of any namespace renders as its plugin's `t` renders it (ERNDL-1320). Registries are per host, so
// catalogs (they hold functions) never cross links.
import { defineFacet } from "../host/index.js";
import { defineRegistry, } from "../registries/index.js";
/** The catalogs plugins contribute, a list per contributor; served on the server, pages and terminals by the kit. */
export const Translations = defineRegistry("chord.translations", { version: 1 });
/** No catalogs: what a host's language has before its `Translations` value arrives. */
export const NO_TRANSLATIONS = { catalogs: new Map(), own: new Map(), locales: [] };
/** The kit's facet serving `Translations` on a host. */
export function translationsFacet() {
    return defineFacet((host) => host.serve(Translations, { compose: composeTranslations }));
}
/**
 * The index of `table`: per namespace and locale the winning catalog, per namespace its declaration (the first by
 * plugin name); conflicts and invalid locales reported.
 */
export function composeTranslations(table, { report }) {
    const catalogs = new Map();
    const own = new Map();
    const locales = new Set();
    for (const { value, plugin } of table) {
        for (const translation of value) {
            const locale = canonicalLocale(translation.locale);
            if (locale === undefined) {
                report({ message: `"${translation.locale}" is no locale (${translation.namespace})`, plugins: [plugin] });
                continue;
            }
            locales.add(locale);
            if (translation.declaration !== undefined)
                keepDeclaration(own, translation.declaration, plugin, report);
            let byLocale = catalogs.get(translation.namespace);
            if (byLocale === undefined) {
                byLocale = new Map();
                catalogs.set(translation.namespace, byLocale);
            }
            const taken = byLocale.get(locale);
            if (taken === undefined || (translation.override === true && taken.value.override !== true)) {
                byLocale.set(locale, { value: translation, plugin });
            }
            else if ((translation.override === true) === (taken.value.override === true)) {
                report({
                    message: `${translation.namespace} in ${locale} is contributed twice`,
                    plugins: [taken.plugin, plugin],
                });
            }
        }
    }
    return { catalogs, own, locales: [...locales].sort() };
}
/** Keeps `source` as its namespace's declaration unless a plugin earlier by name gave one (then reported). */
function keepDeclaration(own, source, plugin, report) {
    const taken = own.get(source.namespace);
    if (taken === undefined)
        own.set(source.namespace, { value: source, plugin });
    else
        report({ message: `${source.namespace}'s declaration is contributed twice`, plugins: [taken.plugin, plugin] });
}
/** `locale` canonical (`pt-br` is `pt-BR`), or `undefined` when it is no language tag. */
export function canonicalLocale(locale) {
    try {
        return Intl.getCanonicalLocales(locale)[0];
    }
    catch {
        return undefined;
    }
}
//# sourceMappingURL=translations.js.map