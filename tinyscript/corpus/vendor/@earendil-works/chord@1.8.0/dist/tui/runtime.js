// `startTerminalRuntime` (slice 11 §4, decisions "Slice 11, P8" and "P9"): the terminal client inside the sandbox, in
// the app's terminal entry (the base bundle the launcher downloaded). A client host like a page's: the plugin scripts
// the launcher brought, loaded with the app's core facets and the kit's themes and translations; the language followed
// from the user's pick and the system's locales the launcher read (scopes' messages redraw on a change); the link to
// the server relayed by the launcher, kept by the same connection loop; `TuiScripts` followed to apply new plugin
// scripts in place; a new base bundle hands over to the launcher, which starts the new one. The app gets the host, the
// bridged terminal, the theme lookup and the launcher's actions.
import { BACKGROUND_CONTEXT } from "../context/index.js";
import { FALLBACK_THEMES, followActiveLanguage, followActiveTheme, REGISTER, startClient, TuiScripts, themesFacet, translationsFacet, } from "../surfaces/index.js";
import { BRIDGE } from "./bridge.js";
import { SandboxChannel } from "./channel.js";
import { BridgeTerminal } from "./terminal.js";
import { TerminalTheme } from "./theme.js";
/** Starts the terminal client inside the sandbox; resolves with its runtime once rendered. */
export async function startTerminalRuntime(options) {
    const channel = new SandboxChannel(takeBridge());
    const { start } = channel;
    const scripts = new SandboxScripts(channel);
    const core = [
        { name: "chord.themes", facet: themesFacet() },
        { name: "chord.translations", facet: translationsFacet() },
        ...(options.core ?? []),
    ];
    const onError = options.onError ?? (() => { });
    const client = await startClient({
        scripts: TuiScripts,
        base: start.base,
        initial: scripts.run(start.combined),
        modules: options.modules,
        core,
        open: (events) => channel.openSocket(events),
        fetchScript: async (entry) => {
            const text = (await channel.request({ kind: "fetch", path: entry.url }));
            const registered = scripts
                .run(text)
                .find(({ plugin, digest }) => plugin === entry.name && digest === entry.digest);
            if (registered === undefined)
                throw new Error(`plugin "${entry.name}": ${entry.url} did not register`);
            return registered;
        },
        serverBase: () => channel.request({ kind: "base" }).then((base) => base, () => undefined),
        outdated: () => channel.outdated(),
        ...(options.canRetry === undefined ? {} : { canRetry: options.canRetry }),
        ...(options.onConnection === undefined ? {} : { onConnection: options.onConnection }),
        environment: TERMINAL_ENVIRONMENT,
        onError,
    });
    const theme = new TerminalTheme(FALLBACK_THEMES[start.mode], start.colors);
    await followActiveTheme(client.host, start.mode, (active) => theme.set(active), BACKGROUND_CONTEXT);
    await followActiveLanguage(client.host, start.locales, () => { }, (report) => onError({ kind: "messages", report }), BACKGROUND_CONTEXT);
    const runtime = {
        host: client.host,
        terminal: new BridgeTerminal(channel),
        theme,
        copy: (text) => channel.request({ kind: "copy", text }).then(Boolean),
        open: (url) => channel.request({ kind: "open", url }).then(Boolean),
        // The launcher's reply: its own data, `null` when declined.
        attach: (path) => channel.request({ kind: "attach", path }).then((file) => file ?? undefined),
        exit: (code) => channel.exit(code),
    };
    options.render(runtime);
    return runtime;
}
/** The bridge the bootstrap left on `globalThis`, taken off it (plugin code never finds it there). */
function takeBridge() {
    const scope = globalThis;
    const bridge = scope[BRIDGE];
    if (bridge === undefined)
        throw new Error("startTerminalRuntime: not inside the terminal's sandbox (no bridge)");
    delete scope[BRIDGE];
    return bridge;
}
/** A terminal has no page wakes: the loop retries on its backoff alone. */
const TERMINAL_ENVIRONMENT = {
    now: () => Date.now(),
    after: (ms, callback) => {
        const timer = setTimeout(callback, ms);
        return () => clearTimeout(timer);
    },
    online: () => true,
    onWake: () => () => { },
};
/** Runs registered scripts' text in the sandbox and collects what registered (`chordFacet`). */
class SandboxScripts {
    #channel;
    /** The scripts the text being run registers. */
    #collected = [];
    constructor(channel) {
        this.#channel = channel;
        globalThis[REGISTER] = (plugin, digest, run) => {
            this.#collected.push({ plugin, digest, run });
        };
    }
    /** Runs `text` (one or more registered scripts): what it registered. */
    run(text) {
        this.#collected = [];
        this.#channel.evaluate(text, "chord-plugins.js");
        return this.#collected;
    }
}
//# sourceMappingURL=runtime.js.map