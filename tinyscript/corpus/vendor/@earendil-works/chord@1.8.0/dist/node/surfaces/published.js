// A client kind's published scripts (slice 11 §1, decisions "Slice 11, P3" and "P5"): what the server serves of the
// kind's plugins, as files under the surface's prefix, and the set its scripts object shows. Each plugin's facet is a
// script that registers itself (`<prefix>plugin/<plugin>.<digest>.js`, its stylesheet beside it), the whole set one
// combined file named by its hash (`<prefix>plugins.<hash>.js`), assets under `<prefix>assets/`; all named by their
// content, served forever. A publication (a rollout shipping the kind) makes one new set when a plugin's script or
// stylesheet changed (a plugin whose new build failed keeps its last script); the files of the last few sets stay
// served for clients that still load them. A plugin's files are encoded once, when it is first published, and shared
// by every set showing it.
import { createHash } from "node:crypto";
import { registeredSource } from "../../surfaces/index.js";
import { CSS, JAVASCRIPT, mimeOf } from "./served.js";
/** How many sets' files stay served: the current one and the few before it, for clients loading them meanwhile. */
const KEPT_SETS = 4;
/** A script's inline source map comment. */
const SOURCE_MAP = /\n\/\/# sourceMappingURL=data:[^\n]*/g;
/** A client kind's published scripts. */
export class PublishedScripts {
    #prefix;
    /** The base bundle's hash every set names. */
    #base;
    /** The published script of each plugin now, in name order. */
    #current = new Map();
    /** The files of the last `KEPT_SETS` sets, newest last, each by path. */
    #sets = [];
    #set;
    constructor(prefix, base) {
        this.#prefix = prefix;
        this.#base = base;
    }
    /** The set published now (after the first `publish`). */
    get set() {
        return this.#set;
    }
    /** A published file by its path, from the last few sets. */
    file(path) {
        for (let index = this.#sets.length - 1; index >= 0; index--) {
            const found = this.#sets[index].get(path);
            if (found !== undefined)
                return found;
        }
        return undefined;
    }
    /**
     * Takes `scripts` (the kind's complete set) as the current one: a failed build keeps its plugin's last script. One
     * new set when any plugin's script or stylesheet changed (its files kept with the last few sets'), else the current
     * set stays. What changed against the set before.
     */
    publish(scripts) {
        const failed = [];
        const next = new Map();
        for (const { plugin, built } of [...scripts].sort((a, b) => order(a.plugin.name, b.plugin.name))) {
            const kept = this.#current.get(plugin.name);
            if (built.kind === "script") {
                const css = built.css?.text;
                const same = kept !== undefined && kept.digest === built.digest && kept.css === css;
                next.set(plugin.name, same ? kept : this.#published(plugin.name, built.digest, built.source, css, built.assets));
                continue;
            }
            failed.push({ plugin: plugin.name, error: new Error(built.errors.join("\n")) });
            if (kept !== undefined)
                next.set(plugin.name, kept);
        }
        const before = this.#current;
        const plugins = {
            added: [...next.keys()].filter((name) => !before.has(name)),
            changed: [...next].filter(([name, now]) => before.has(name) && before.get(name) !== now).map(([name]) => name),
            removed: [...before.keys()].filter((name) => !next.has(name)),
        };
        const changed = plugins.added.length + plugins.changed.length + plugins.removed.length > 0;
        if (this.#set !== undefined && !changed)
            return { plugins, failed };
        const combined = this.#combinedFile(next);
        this.#current = next;
        this.#sets.push(filesOf(next, combined));
        if (this.#sets.length > KEPT_SETS)
            this.#sets.shift();
        const entries = [...next].map(([name, { digest, script, style }]) => ({
            name,
            digest,
            url: script.path,
            ...(style === undefined ? {} : { css: style.path }),
        }));
        this.#set = { base: this.#base, combined: combined.path, plugins: entries };
        return { plugins, failed };
    }
    /** Plugin `name`'s published script of `digest`: its files encoded once. */
    #published(name, digest, source, css, assets) {
        const text = registeredSource(name, digest, source);
        // A plugin name (`@scope/name`) as one path segment, its slash a tilde: the set's URLs are looked up as they are,
        // never parsed back.
        const stem = `${this.#prefix}plugin/${name.replace("/", "~")}.${digest}`;
        const script = { path: `${stem}.js`, file: { mime: JAVASCRIPT, bytes: new TextEncoder().encode(text) } };
        // Named by its own content too.
        const style = css === undefined
            ? undefined
            : {
                path: `${stem}.${createHash("sha256").update(css).digest("hex").slice(0, 16)}.css`,
                file: { mime: CSS, bytes: new TextEncoder().encode(css) },
            };
        const files = assets.map((asset) => ({
            path: `${this.#prefix}assets/${asset.name}`,
            file: { mime: mimeOf(asset.name), bytes: asset.bytes },
        }));
        return { digest, css, script, combined: text.replace(SOURCE_MAP, ""), style, assets: files };
    }
    /**
     * The combined file of `scripts` (without source maps: a browser reads only one per file, so they would be bytes for
     * nothing), named by its hash.
     */
    #combinedFile(scripts) {
        const body = [...scripts.values()].map(({ combined }) => combined).join("");
        const hash = createHash("sha256").update(body).digest("hex").slice(0, 16);
        return {
            path: `${this.#prefix}plugins.${hash}.js`,
            file: { mime: JAVASCRIPT, bytes: new TextEncoder().encode(body) },
        };
    }
}
/** A set's files by path: each plugin's script, stylesheet and assets, the combined file. */
function filesOf(scripts, combined) {
    const files = new Map();
    for (const { script, style, assets } of scripts.values()) {
        files.set(script.path, script.file);
        if (style !== undefined)
            files.set(style.path, style.file);
        for (const asset of assets)
            files.set(asset.path, asset.file);
    }
    files.set(combined.path, combined.file);
    return files;
}
/** Plugin names in code-unit order: the set's order, the same on every server. */
function order(a, b) {
    return a < b ? -1 : a > b ? 1 : 0;
}
//# sourceMappingURL=published.js.map