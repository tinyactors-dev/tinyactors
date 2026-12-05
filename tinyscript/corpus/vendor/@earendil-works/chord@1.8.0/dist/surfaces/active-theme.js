// The active theme of a client (slice 11 §4b): the `Themes` registry on the client's host (served there by the kit),
// the user's `ThemeChoice` (held on the server; until it binds, or when the app serves none, the first theme of each
// mode) and the client's mode, combined; each change calls the client's writer (CSS variables on a page, the colour
// lookup in a terminal).
import { withAbortSignal } from "../context/index.js";
import { followValue } from "../state/internal.js";
import { ThemeChoice } from "./theme-choice.js";
import { activeTheme, Themes } from "./themes.js";
/**
 * Follows the active theme on `host` for `mode`, calling `changed` with it at once (the fallback or the first of its
 * mode) and at every change of the registry, the user's pick or the mode, until `stop`.
 */
export async function followActiveTheme(host, mode, changed, context) {
    const abort = new AbortController();
    const ctx = withAbortSignal(abort.signal, context);
    let themes = [];
    let pick = { dark: null, light: null };
    let current = mode;
    const update = () => changed(activeTheme(themes, pick, current));
    update();
    await followValue(await host.registry(Themes, ctx), (value) => {
        themes = value;
        update();
    }, ctx);
    const choice = host.hold(ThemeChoice, {}, ctx);
    let atStart = true;
    followValue(choice.pick, (value) => {
        // The pick at the start writes only a theme it changes (themes are the registry's values or a fallback
        // constant: the same theme is the same object), so a start without a pick writes no third time; every later
        // pick writes, as every change does.
        const unchanged = atStart && activeTheme(themes, value, current) === activeTheme(themes, pick, current);
        atStart = false;
        pick = value;
        if (!unchanged)
            update();
    }, ctx).catch(() => {
        // The hold ended (the follower stopped) before its first value, or `changed` threw on it (its watch stopped).
    });
    return {
        setMode: (next) => {
            current = next;
            update();
        },
        stop: () => {
            abort.abort();
            choice.release();
        },
    };
}
//# sourceMappingURL=active-theme.js.map