// / <reference lib="dom" /> `startPage` (slice 11 §2, decisions "Slice 11, P4" to "P6"): a page's client host, in the
// app's web entry (the base bundle). It takes the plugin scripts the page's combined file registered, loads them with
// the app's core facets and the kit's themes and translations, follows the theme and the language, keeps its link to
// the server (the connection loop), follows `WebScripts` to apply new plugin scripts in place, reloads the page when
// the server's base bundle changed, records its telemetry when asked (sent to the server's `PageTelemetry`), and hands
// the host to the app's render.
import { BACKGROUND_CONTEXT } from "../context/index.js";
import { webSocketLink } from "../link/index.js";
import { startClient, themesFacet, translationsFacet, WebScripts, } from "../surfaces/index.js";
import { sendPageTelemetry, TelemetryRecorder } from "../telemetry-ingest/index.js";
import { pageEnvironment } from "./environment.js";
import { followLanguage } from "./language.js";
import { PageScripts } from "./scripts.js";
import { PageStyles } from "./styles.js";
import { followThemes } from "./themes.js";
/** Where the web surface's files live (the server's `WEB_PREFIX`). */
const PREFIX = "/_chord/web/";
/** Starts the page; resolves with its client once rendered. */
export async function startPage(options) {
    // Written by the page's inline bootstrap (the server's `PageAssets.bootstrap`).
    const bootstrap = globalThis.chordPage;
    if (bootstrap === undefined)
        throw new Error("startPage: the page has no Chord bootstrap (PageAssets.bootstrap)");
    const scripts = new PageScripts(bootstrap);
    // From here on `PageStyles` follows the stylesheets' loads itself.
    document.removeEventListener("load", bootstrap.watching, true);
    document.removeEventListener("error", bootstrap.watching, true);
    const themes = options.themes !== false;
    const core = [
        ...(themes ? [{ name: "chord.themes", facet: themesFacet() }] : []),
        { name: "chord.translations", facet: translationsFacet() },
        ...(options.core ?? []),
    ];
    const onError = options.onError ?? ((error) => console.error("chord page:", error));
    let recorder;
    const telemetry = options.telemetry === true
        ? (incarnation) => {
            recorder = new TelemetryRecorder(() => `browser:${incarnation()}`, PAGE_QUEUE);
            return recorder;
        }
        : undefined;
    const client = await startClient({
        scripts: WebScripts,
        base: scripts.base,
        initial: scripts.initial,
        modules: options.modules,
        core,
        open: (events) => {
            const socket = options.connect();
            socket.addEventListener("open", () => events.opened());
            socket.addEventListener("message", () => events.received());
            return webSocketLink(socket);
        },
        ...(options.limits === undefined ? {} : { limits: options.limits }),
        fetchScript: (entry) => scripts.fetch(entry),
        serverBase,
        outdated: () => location.reload(),
        ...(options.canRetry === undefined ? {} : { canRetry: options.canRetry }),
        ...(options.onConnection === undefined ? {} : { onConnection: options.onConnection }),
        styles: new PageStyles(bootstrap.styles, bootstrap.links, onError),
        environment: pageEnvironment(),
        ...(telemetry === undefined ? {} : { telemetry }),
        ...(options.follow === false ? { follow: false } : {}),
        onError,
    });
    if (recorder !== undefined)
        sendEvery(sendPageTelemetry(client.host, recorder, BACKGROUND_CONTEXT));
    if (themes)
        await followThemes(client.host, BACKGROUND_CONTEXT);
    await followLanguage(client.host, (report) => onError({ kind: "messages", report }), BACKGROUND_CONTEXT);
    options.render(client.host);
    return client;
}
/** How many finished spans a page keeps while it cannot send (past it new ones are dropped). */
const PAGE_QUEUE = 1000;
/** How often a page sends its finished spans. */
const PAGE_SEND_MS = 3000;
/** Sends with `sender` every `PAGE_SEND_MS` and at once when the page is hidden (it may not come back). */
function sendEvery(sender) {
    setInterval(() => void sender.send(false), PAGE_SEND_MS);
    document.addEventListener("visibilitychange", () => {
        if (document.visibilityState === "hidden")
            void sender.send(true);
    });
}
/** The server's current base bundle hash (`undefined` when it cannot be asked: offline, restarting). */
async function serverBase() {
    try {
        const response = await fetch(`${PREFIX}base`, { cache: "no-store", credentials: "same-origin" });
        return response.ok ? (await response.json()) : undefined;
    }
    catch {
        return undefined;
    }
}
//# sourceMappingURL=page.js.map