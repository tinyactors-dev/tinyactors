/// <reference lib="dom" />
// The page's themes (slice 11 §4b, decision "Looks and themes"): the active theme written as CSS custom properties on
// `:root` (and `color-scheme`), following the registry, the user's pick and the system's colour scheme; no reload. The
// app's stylesheet and the plugins' CSS read the variables.
import { followActiveTheme, themeVariables } from "../surfaces/index.js";
/** Follows the themes on `host` and writes the active one on `:root` until the returned stop. */
export async function followThemes(host, context) {
    const scheme = matchMedia("(prefers-color-scheme: dark)");
    let written = [];
    const follower = await followActiveTheme(host, scheme.matches ? "dark" : "light", (theme) => {
        written = writeVariables(themeVariables(theme), written);
        document.documentElement.style.colorScheme = theme.mode;
    }, context);
    const schemeChanged = () => follower.setMode(scheme.matches ? "dark" : "light");
    scheme.addEventListener("change", schemeChanged);
    return () => {
        follower.stop();
        scheme.removeEventListener("change", schemeChanged);
    };
}
/** Sets `variables` on `:root`, removing those of `before` it no longer has; the names it set. */
function writeVariables(variables, before) {
    const style = document.documentElement.style;
    for (const name of before)
        if (!Object.hasOwn(variables, name))
            style.removeProperty(name);
    for (const [name, value] of Object.entries(variables))
        style.setProperty(name, value);
    return Object.keys(variables);
}
//# sourceMappingURL=themes.js.map