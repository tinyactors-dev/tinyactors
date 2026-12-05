// Discovery (slice 7c §1, slice 12 §2, §4): the plugins under the app's roots, found by listing each root and reading
// only `package.json` files. Each directory at a root's top is a package: the plugins its `chord.plugins` manifest
// lists (decision "`chord.plugins` is a package's manifest of plugins"), else by convention itself when its top has
// facet files, else its subfolders with a `package.json` (a checkout of several), else itself (contracts only). Files
// named `<name>.<kind>.<ext>` at a root's top are single-file plugins grouped by name. Facet files are the ones named
// after the app's facet kinds. Plugins never overlap (a root inside another root's plugin): the earlier root's plugin
// is kept. Nothing parses or runs plugin code. A call that finds no descriptor (EMFILE, ENFILE) observed nothing: it is
// never taken for a missing entry or an invalid manifest, and the root it was listing has no answer (D207).
import { readdir, readFile, realpath, stat } from "node:fs/promises";
import { dirname, isAbsolute, join, relative, resolve, sep } from "node:path";
import { isPluginName } from "../../host/staging.js";
import { contentHash } from "./base-inputs.js";
import { outOfDescriptors } from "./content-reads.js";
/** Whether `root` is marked `installed`. */
export function installedRoot(root) {
    return typeof root !== "string" && root.installed === true;
}
/** `node:fs/promises`' calls, run as they are. */
const NODE_IO = discoveryIo((call) => call());
/**
 * Lists every root: its packages' plugins (by their manifests or by convention) and its single-file plugins. Reported,
 * not plugins: a directory without any `package.json`, an invalid one, name or manifest, two files of one facet kind,
 * a name an earlier root (or an earlier entry of the same root) has already, a plugin inside or around an earlier
 * one's directory (or files); a single-file plugin named like a directory plugin of its root loses to it; a required
 * root that does not exist. A missing root that is not required is empty. Plugins sorted by name. Rejects with Node's
 * error when a call found no descriptor (EMFILE, ENFILE): what it could not read is no answer.
 */
export async function discoverPlugins(roots, options, context) {
    const listings = [];
    for (const root of roots) {
        const listed = await listPluginRoot(root, options, NODE_IO, context);
        if (listed.kind === "unknown")
            throw listed.error;
        listings.push(listed.discovery);
    }
    return mergeRootListings(listings);
}
/**
 * `node:fs/promises`' calls as a `DiscoveryIo`, each run through `run`: the plugins component's runs each with a
 * descriptor of the watcher's limiter under the build's context (D207); `discoverPlugins` runs them as they are.
 */
export function discoveryIo(run) {
    const through = (call) => async (path) => {
        try {
            return await run(() => call(path));
        }
        catch (error) {
            throw outOfDescriptors(error) ? new UnknownRead(path, error) : error;
        }
    };
    return {
        readdir: through((path) => readdir(path)),
        readdirTyped: through((path) => readdir(path, { withFileTypes: true })),
        stat: through((path) => stat(path)),
        realpath: through((path) => realpath(path)),
        readFile: through((path) => readFile(path)),
    };
}
/**
 * The discovery of one root (`discoverPlugins` merges the roots' in order) through `io`: what every build lists again
 * but an installed root's (D191, D210).
 */
export async function listPluginRoot(root, options, io, context) {
    const { path, required } = typeof root === "string" ? { path: root, required: false } : root;
    try {
        return { kind: "listed", discovery: await listRoot(path, required === true, options.kinds, io, context) };
    }
    catch (error) {
        if (!(error instanceof UnknownRead))
            throw error;
        return { kind: "unknown", path: error.path, error: error.cause };
    }
}
/** A call of discovery's that found no descriptor (EMFILE, ENFILE): nothing was observed at `path`. */
class UnknownRead extends Error {
    path;
    constructor(path, cause) {
        super(`plugins: no descriptor to read ${path}`, { cause });
        this.path = path;
    }
}
/** The roots' discoveries merged in order (`discoverPlugins`' rules for names and paths two roots have). */
export function mergeRootListings(listings) {
    const plugins = new Map();
    const problems = [];
    const owners = new PathOwners();
    for (const listed of listings) {
        problems.push(...listed.problems);
        for (const plugin of listed.plugins) {
            const error = duplicate(plugin, plugins, owners);
            if (error !== undefined) {
                problems.push({ path: pathOf(plugin), error, root: plugin.root, required: plugin.required });
                continue;
            }
            plugins.set(plugin.name, plugin);
            owners.add(plugin);
        }
    }
    const sorted = [...plugins.values()].sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));
    return { plugins: sorted, problems };
}
/**
 * The plugins of the package in `dir` (its manifest's folders, or by convention) and its problems, recorded as of
 * `at.root`: what `installPlugin` checks a package with before it moves it into a root.
 */
export async function discoverPackage(dir, at, context) {
    context.abortSignal?.throwIfAborted();
    let found;
    try {
        found = await packageAt(await NODE_IO.realpath(dir), at, NODE_IO);
    }
    catch (error) {
        // No descriptor: Node's error, as `discoverPlugins` rejects with it.
        throw error instanceof UnknownRead ? error.cause : error;
    }
    return { plugins: pluginsOf(found), problems: problemsOf(found, at) };
}
/** The key of `plugin`'s facet of `kind`, `plugin\u0000kind`: how builds and their records of a facet are keyed. */
export function facetKey(plugin, kind) {
    return `${plugin}\u0000${kind}`;
}
/** The facets `discovery` found, each by its `facetKey`. */
export function facetKeys(discovery) {
    const keys = new Set();
    for (const plugin of discovery.plugins) {
        for (const kind of Object.keys(plugin.facets))
            keys.add(facetKey(plugin.name, kind));
    }
    return keys;
}
/**
 * Whether two records of one plugin build the same: the same root and requiredness (the import rules and `load`'s
 * depend on them: a plugin another root wins now is built again, D207), directory, layout and facet files (else its
 * code moved).
 */
export function samePlugin(before, after) {
    if (before.root !== after.root || before.required !== after.required)
        return false;
    if (before.dir !== after.dir || before.layout !== after.layout)
        return false;
    const kinds = Object.keys(before.facets);
    if (kinds.length !== Object.keys(after.facets).length)
        return false;
    return kinds.every((kind) => before.facets[kind] === after.facets[kind]);
}
/** The facet files' extensions, in no order of preference: two files of one kind are reported. */
export const FACET_EXTENSIONS = [".ts", ".tsx", ".js", ".mjs"];
/** The plugins of one root, directory plugins first, and its problems, read through `io`. */
async function listRoot(path, required, kinds, io, context) {
    const entries = await entriesOf(path, io);
    if (entries === undefined) {
        if (!required)
            return { plugins: [], problems: [] };
        return { plugins: [], problems: [{ path, error: "the required root does not exist", root: path, required }] };
    }
    const root = await io.realpath(path);
    const at = { root, required, kinds };
    const plugins = [];
    const problems = [];
    for (const dir of entries.dirs) {
        context.abortSignal?.throwIfAborted();
        const found = await packageAt(dir, at, io);
        plugins.push(...pluginsOf(found));
        problems.push(...problemsOf(found, at));
    }
    const files = singleFilePlugins(entries.files, at);
    problems.push(...files.problems);
    for (const plugin of files.plugins) {
        const directory = plugins.find((each) => each.name === plugin.name);
        if (directory === undefined)
            plugins.push(plugin);
        else {
            const error = `plugin "${plugin.name}" is in ${directory.dir} already`;
            problems.push({ path: pathOf(plugin), error, root, required });
        }
    }
    return { plugins, problems };
}
/** The plugins among `found`. */
function pluginsOf(found) {
    return found.flatMap((each) => (each.kind === "plugin" ? [each.plugin] : []));
}
/** The problems among `found`, each in the root of `at`. */
function problemsOf(found, at) {
    return found.flatMap((each) => each.kind === "problem" ? [{ path: each.path, error: each.error, ...rootOf(at) }] : []);
}
/**
 * Why `plugin` loses to one kept already (`plugins` by name, `owners` by path), or `undefined`: its name is taken, or
 * its directory (a single-file plugin: its files) lies inside or around a kept plugin's (overlapping roots). Plugins
 * never overlap, so every path has one owner, for builds and the watcher alike.
 */
function duplicate(plugin, plugins, owners) {
    const other = plugins.get(plugin.name);
    if (other !== undefined)
        return `plugin "${plugin.name}" is in ${other.dir} already`;
    const overlapped = owners.overlapping(plugin);
    if (overlapped === undefined)
        return undefined;
    return `plugin "${plugin.name}" overlaps plugin "${overlapped.name}" (${pathOf(overlapped)}): plugins never lie inside one another`;
}
/**
 * The paths of the plugins kept so far: a directory plugin's directory, a single-file plugin's files (single-file
 * plugins share their root, never a file). A check walks the new plugin's paths' ancestors, never the plugins.
 */
class PathOwners {
    /** The kept directory plugins by directory. */
    #directories = new Map();
    /** Every proper ancestor of a kept path, with a plugin below it. */
    #above = new Map();
    /** A kept plugin one of whose paths lies inside or around one of `plugin`'s (or is it), if any. */
    overlapping(plugin) {
        for (const path of pathsOf(plugin)) {
            const below = plugin.layout === "directory" ? this.#above.get(path) : undefined;
            if (below !== undefined)
                return below;
            for (let at = path;; at = dirname(at)) {
                const owner = this.#directories.get(at);
                if (owner !== undefined)
                    return owner;
                if (at === dirname(at))
                    break;
            }
        }
        return undefined;
    }
    /** Keeps `plugin`'s paths. */
    add(plugin) {
        if (plugin.layout === "directory")
            this.#directories.set(plugin.dir, plugin);
        for (const path of pathsOf(plugin)) {
            // An ancestor known already has its own ancestors known too.
            for (let at = dirname(path); !this.#above.has(at); at = dirname(at)) {
                this.#above.set(at, plugin);
                if (at === dirname(at))
                    break;
            }
        }
    }
}
/** The paths `plugin` owns: its directory, or a single-file plugin's files. */
function pathsOf(plugin) {
    return plugin.layout === "directory" ? [plugin.dir] : Object.values(plugin.facets);
}
/** The plugin's path to report: its directory, or a single-file plugin's first facet file. */
function pathOf(plugin) {
    return plugin.layout === "directory" ? plugin.dir : Object.values(plugin.facets)[0];
}
/**
 * The directories (by real path) and plain files directly under `path`, in name order; `undefined` when it does not
 * exist. Hidden entries and `node_modules` are not plugins.
 */
async function entriesOf(path, io) {
    let names;
    try {
        names = (await io.readdir(path)).sort();
    }
    catch (error) {
        if (error.code === "ENOENT")
            return undefined;
        throw error;
    }
    const dirs = [];
    const files = [];
    for (const name of names) {
        if (name.startsWith(".") || name === "node_modules")
            continue;
        const entry = join(path, name);
        // `stat` follows a symlink: a linked plugin directory is listed by its real path.
        const info = await io.stat(entry).catch(unlessUnknown);
        if (info?.isDirectory() === true)
            dirs.push(await io.realpath(entry));
        else if (info?.isFile() === true)
            files.push(name);
    }
    return { dirs, files };
}
/** A call's failure as nothing there (`undefined`), unless it found no descriptor: that observed nothing; rethrown. */
function unlessUnknown(error) {
    if (error instanceof UnknownRead)
        throw error;
    return undefined;
}
/**
 * The `package.json` of `dir`, with the hash of the bytes parsed; a read that found no descriptor rejects (it observed
 * nothing: no missing or invalid manifest).
 */
async function manifestOf(dir, io) {
    try {
        const bytes = await io.readFile(join(dir, "package.json"));
        return { kind: "read", value: JSON.parse(bytes.toString("utf8")), hash: contentHash(bytes) };
    }
    catch (error) {
        if (error instanceof UnknownRead)
            throw error;
        if (error.code === "ENOENT")
            return { kind: "missing" };
        return { kind: "invalid", error: `package.json: ${error.message}` };
    }
}
/**
 * The plugins of the package in `dir` (a real path): its manifest's folders; without a manifest itself when its top
 * has facet files, else its subfolders with a `package.json`, else itself; without a `package.json` its subfolders
 * with one (a checkout of several), else a problem.
 */
async function packageAt(dir, at, io) {
    const manifest = await manifestOf(dir, io);
    if (manifest.kind === "invalid")
        return [{ kind: "problem", path: dir, error: manifest.error }];
    const value = manifest.kind === "read" ? manifest.value : null;
    const listed = value?.chord?.plugins;
    if (listed !== undefined)
        return manifestPlugins(dir, listed, at, io);
    if (manifest.kind === "read" && (await hasFacetFile(dir, at.kinds, io)))
        return [await pluginAt(dir, manifest, at, io)];
    const inner = [];
    for (const sub of (await entriesOf(dir, io))?.dirs ?? []) {
        const found = await manifestOf(sub, io);
        if (found.kind !== "missing")
            inner.push(await pluginAt(sub, found, at, io));
    }
    if (inner.length > 0)
        return inner;
    if (manifest.kind === "read")
        return [await pluginAt(dir, manifest, at, io)];
    return [{ kind: "problem", path: dir, error: "no package.json" }];
}
/** Whether `dir`'s top has a facet file of one of `kinds`. */
async function hasFacetFile(dir, kinds, io) {
    const files = new Set(await io.readdir(dir));
    return kinds.some((kind) => FACET_EXTENSIONS.some((extension) => files.has(`${kind}${extension}`)));
}
/**
 * The plugins `chord.plugins` (`listed`: folders of the package, as paths, globs and `!` exclusions, as pi's
 * `pi.extensions`) of the package in `dir` names: each a folder with a `package.json` (the package itself when listed
 * as `.`). A manifest that is no list of strings, an entry or a link leaving the package, a listed path that is no
 * directory, and a listing of nothing are problems.
 */
async function manifestPlugins(dir, listed, at, io) {
    const problem = (error) => [
        { kind: "problem", path: dir, error: `package.json: chord.plugins ${error}` },
    ];
    if (!Array.isArray(listed) || !listed.every((each) => typeof each === "string")) {
        return problem("is not a list of plugin folders");
    }
    const entries = listed;
    const excludes = entries.filter((each) => each.startsWith("!")).map((each) => posix(each.slice(1)));
    const folders = new Set();
    for (const entry of entries.filter((each) => !each.startsWith("!"))) {
        const matched = /[*?]/.test(entry) ? await globFolders(dir, posix(entry), io) : [resolve(dir, entry)];
        for (const folder of matched) {
            const rest = relative(dir, folder);
            if (rest.startsWith("..") || isAbsolute(rest))
                return problem(`"${entry}" leaves the package`);
            if (!excludes.some((exclude) => matchesGlob(posix(rest) || ".", exclude)))
                folders.add(folder);
        }
    }
    // One plugin inside another's directory would make the outer one's imports of it its own files, not copies.
    const sorted = [...folders].sort();
    for (const inner of sorted) {
        const outer = sorted.find((folder) => insideDir(folder, inner));
        if (outer !== undefined) {
            const listed = (folder) => posix(relative(dir, folder)) || ".";
            return problem(`lists "${listed(inner)}" inside the listed "${listed(outer)}"`);
        }
    }
    if (folders.size === 0)
        return problem("lists no plugin folder");
    const found = [];
    for (const folder of sorted) {
        const info = await io.stat(folder).catch(unlessUnknown);
        if (info?.isDirectory() !== true) {
            found.push({ kind: "problem", path: folder, error: "listed in chord.plugins, not a directory" });
            continue;
        }
        const real = await io.realpath(folder);
        const rest = relative(dir, real);
        if (rest.startsWith("..") || isAbsolute(rest)) {
            found.push({ kind: "problem", path: folder, error: "listed in chord.plugins, links out of the package" });
            continue;
        }
        found.push(await pluginAt(real, await manifestOf(real, io), at, io));
    }
    return found;
}
/** `path` with `/` separators and no leading `./` (as manifests and globs write paths). */
function posix(path) {
    return path.split(sep).join("/").replace(/^\.\//, "");
}
/** Whether `path` lies inside directory `dir` (both absolute). */
function insideDir(dir, path) {
    const rest = relative(dir, path);
    return rest !== "" && !rest.startsWith("..") && !isAbsolute(rest);
}
/**
 * Whether the `/`-separated `path` matches the glob `pattern`: `*` and `?` within one segment, `**` across segments
 * (`node:path`'s `matchesGlob` is experimental in Node 22, Chord's floor); anything else literal.
 */
function matchesGlob(path, pattern) {
    let source = "";
    for (let at = 0; at < pattern.length; at++) {
        const char = pattern[at];
        if (pattern.startsWith("**/", at)) {
            source += "(?:.*/)?";
            at += 2;
        }
        else if (pattern.startsWith("**", at)) {
            source += ".*";
            at += 1;
        }
        else if (char === "*")
            source += "[^/]*";
        else if (char === "?")
            source += "[^/]";
        else
            source += char.replace(/[.+^${}()|[\]\\]/g, "\\$&");
    }
    return new RegExp(`^${source}$`).test(path);
}
/** How deep a glob of `chord.plugins` looks for folders. */
const GLOB_DEPTH = 6;
/** The folders under `dir` (hidden ones and `node_modules` skipped, `GLOB_DEPTH` deep) whose path matches `pattern`. */
async function globFolders(dir, pattern, io) {
    const found = [];
    const walk = async (at, depth) => {
        if (depth > GLOB_DEPTH)
            return;
        let entries;
        try {
            entries = await io.readdirTyped(at);
        }
        catch (error) {
            // Gone or unreadable: nothing to match there; no descriptor: nothing observed.
            if (error instanceof UnknownRead)
                throw error;
            return;
        }
        for (const entry of entries) {
            if (!entry.isDirectory() || entry.name.startsWith(".") || entry.name === "node_modules")
                continue;
            const path = join(at, entry.name);
            if (matchesGlob(posix(relative(dir, path)), pattern))
                found.push(path);
            await walk(path, depth + 1);
        }
    };
    await walk(dir, 1);
    return found;
}
/** The plugin in `dir` (its real path) with its `package.json` read as `manifest`, or why it is none. */
async function pluginAt(dir, manifest, at, io) {
    const problem = (error) => ({ kind: "problem", path: dir, error });
    if (manifest.kind === "missing")
        return problem("no package.json");
    if (manifest.kind === "invalid")
        return problem(manifest.error);
    // A trust boundary: a plugin's own `package.json`.
    const { name, dependencies, chord } = (manifest.value ?? {});
    if (typeof name !== "string" || !isPluginName(name)) {
        return problem(`package.json: ${JSON.stringify(name)} is not a valid plugin name`);
    }
    const external = chord?.external ?? [];
    if (!Array.isArray(external) || !external.every((each) => typeof each === "string")) {
        return problem("package.json: chord.external is not a list of package names");
    }
    const files = new Set(await io.readdir(dir));
    const facets = {};
    for (const kind of at.kinds) {
        const named = FACET_EXTENSIONS.map((extension) => `${kind}${extension}`).filter((file) => files.has(file));
        if (named.length > 1)
            return problem(`two ${kind} facets: ${named.join(", ")}`);
        if (named.length === 1)
            facets[kind] = join(dir, named[0]);
    }
    const packages = typeof dependencies === "object" && dependencies !== null ? Object.keys(dependencies) : [];
    const plugin = {
        name,
        dir,
        root: at.root,
        required: at.required,
        layout: "directory",
        facets,
        dependencies: packages,
        external,
        manifest: manifest.hash,
    };
    return { kind: "plugin", plugin };
}
/**
 * The single-file plugins among a root's top files: `<name>.<kind>.<ext>` with `<kind>` one of the app's kinds and
 * `<ext>` a facet extension, grouped by `<name>` (an unscoped plugin name, else reported; two files of one kind
 * reported). Other files are not plugins.
 */
function singleFilePlugins(files, at) {
    const groups = new Map();
    for (const file of files) {
        const parsed = singleFileName(file, at.kinds);
        if (parsed === undefined)
            continue;
        const kinds = groups.get(parsed.name) ?? new Map();
        groups.set(parsed.name, kinds);
        kinds.set(parsed.kind, [...(kinds.get(parsed.kind) ?? []), file]);
    }
    const plugins = [];
    const problems = [];
    for (const [name, kinds] of groups) {
        const first = join(at.root, [...kinds.values()][0][0]);
        if (!isPluginName(name) || name.startsWith("@")) {
            problems.push({ path: first, error: `"${name}" is not a valid unscoped plugin name`, ...rootOf(at) });
            continue;
        }
        const twice = [...kinds].find(([, named]) => named.length > 1);
        if (twice !== undefined) {
            problems.push({ path: first, error: `two ${twice[0]} facets: ${twice[1].join(", ")}`, ...rootOf(at) });
            continue;
        }
        const facets = Object.fromEntries([...kinds].map(([kind, [file]]) => [kind, join(at.root, file)]));
        const record = { root: at.root, required: at.required, dependencies: [], external: [] };
        plugins.push({ name, dir: at.root, layout: "file", facets, ...record });
    }
    return { plugins, problems };
}
/** The plugin name and kind of a single-file plugin's file name (`hello.server.ts`), or `undefined` for another file. */
function singleFileName(file, kinds) {
    const extension = FACET_EXTENSIONS.find((each) => file.endsWith(each));
    if (extension === undefined)
        return undefined;
    const stem = file.slice(0, -extension.length);
    const dot = stem.lastIndexOf(".");
    if (dot <= 0)
        return undefined;
    const kind = stem.slice(dot + 1);
    return kinds.includes(kind) ? { name: stem.slice(0, dot), kind } : undefined;
}
/** A problem's root fields for a root's context. */
function rootOf(at) {
    return { root: at.root, required: at.required };
}
//# sourceMappingURL=discover.js.map