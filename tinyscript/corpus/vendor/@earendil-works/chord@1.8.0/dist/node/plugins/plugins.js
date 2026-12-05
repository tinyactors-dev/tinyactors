// The plugins component (slice 7c §4, §5; decision "Slice 7c's points"; slice 10 D11, D12; slice 12 §1, §5): discovery,
// builds checked against the app's API, installs and the watcher, and per kind the complete current set of scripts
// (built on first use, updated by every rollout that ships the kind), which its plugin runtime loads and reloads hosts
// with: unchanged plugins as the same facet objects, removed ones left out, a failed build or evaluation keeping the
// plugin's loaded facet. `rollout` runs the app's steps in order (one result per host) and clears the marks of plugins
// applied on every host of every step.
import { awaitWithContext, withAbortSignal, withCancel, withoutAbortSignal, } from "../../context/index.js";
import { Batch } from "../../state/internal.js";
import { buildFacet } from "./build.js";
import { discoveryIo, facetKey, facetKeys, installedRoot, listPluginRoot, mergeRootListings, samePlugin, } from "./discover.js";
import { installDependencies, installPlugin } from "./install.js";
import { createPluginRuntime, PluginError } from "./runtime.js";
import { PluginWatcher } from "./watcher.js";
/** Creates the plugins component (and its plugin runtime) and starts the watcher. Discovery runs at first use. */
export function createPlugins(options, context) {
    return new PluginsComponent(options, context);
}
class PluginsComponent {
    #options;
    #watcher;
    #runtime;
    #discovery = { plugins: [], problems: [] };
    #discovered = false;
    /** The first discovery while under way: every first use meanwhile waits for it, none lists again (D207). */
    #first;
    /**
     * Each root's last complete listing, by its index in `roots`: what a root whose listing found no descriptor keeps
     * (D207).
     */
    #listings = [];
    /**
     * Each installed root's listing, by its index in `roots`, made once (in the component's own context, shared while
     * under way, dropped when it failed or found no descriptor): an installed root changes only by an upgrade, which
     * restarts (D26), so no later discovery reads it again (D191, D210).
     */
    #installed = new Map();
    /** The latest build of every (plugin, kind) built so far, by `facetKey`. */
    #built = new Map();
    /**
     * The latest build started of every (plugin, kind), by `facetKey`: only it publishes what it built (the
     * cache above, the watcher's record), so a late, older build never replaces a newer one's or revives a facet
     * discovery forgot (D122).
     */
    #latest = new Map();
    /** The number the next build started takes. */
    #builds = 0;
    /** The current set of each kind used so far, by plugin name. */
    #current = new Map();
    /** Each kind's first set while it is made: every first use meanwhile waits for the same builds. */
    #making = new Map();
    /** The kind each loaded host was loaded with, held as long as the host is. */
    #kinds = new WeakMap();
    /** The marks each build started from, held as long as its result is (a rollout given a copy clears none). */
    #snapshots = new WeakMap();
    /** The latest apply, settled to nothing: the next one starts after it. */
    #applying = Promise.resolve();
    /** The component's own work (a first making), not any caller's: it ends at `close`. */
    #own;
    constructor(options, context) {
        this.#options = options;
        this.#own = withCancel(withoutAbortSignal(context));
        this.#runtime = createPluginRuntime();
        const batch = new Batch((error) => options.onError(error), undefined);
        this.#watcher = new PluginWatcher({
            roots: options.roots,
            base: options.base ?? [],
            kinds: Object.keys(options.kinds),
            failed: (error) => options.onError({ kind: "watch_failed", error }),
            compareFailed: (paths, error) => options.onError({ kind: "compare_failed", paths, error }),
        }, batch);
    }
    get state() {
        // Its value is a `PluginsState`.
        return this.#watcher;
    }
    get discovery() {
        return this.#discovery;
    }
    async build(names, context) {
        const before = new Map(this.#discovery.plugins.map((plugin) => [plugin.name, plugin]));
        // Discovery runs again in full (an installed root's kept): whatever discovery would find, a build finds, whatever
        // events came (D191).
        await this.#discover(context);
        const now = this.#discovery.plugins;
        const kept = new Set(now.map((plugin) => plugin.name));
        const removed = [...before.keys()].filter((name) => !kept.has(name));
        // What copied a file of a removed plugin builds again: else it keeps running code the app no longer has, its mark
        // latched until someone named it.
        const readers = this.#watcher.markReaders(before.values(), now);
        // A plugin that builds otherwise now is built again too: its files moved (a single file became a directory, a
        // facet file came or went), or another root wins it (its import rules and requiredness are that root's).
        const wanted = now.filter((plugin) => {
            const previous = before.get(plugin.name);
            return (names.includes(plugin.name) ||
                readers.includes(plugin.name) ||
                previous === undefined ||
                !samePlugin(previous, plugin));
        });
        const snapshot = this.#watcher.snapshot([...wanted.map(({ name }) => name), ...removed]);
        const facets = await Promise.all(wanted.flatMap((plugin) => Object.keys(plugin.facets).map((kind) => this.#buildOne(plugin, kind, context))));
        const plugins = Object.fromEntries(wanted.map((plugin) => [plugin.name, plugin]));
        const built = { facets, plugins, removed };
        this.#snapshots.set(built, snapshot);
        return built;
    }
    async scripts(kind, context) {
        return [...(await this.#set(kind, context)).values()];
    }
    current(kind) {
        const set = this.#current.get(kind);
        return set === undefined ? undefined : [...set.values()];
    }
    async load(host, options, context) {
        const { kind, core, modules } = options;
        const scripts = await this.scripts(kind, context);
        this.#kinds.set(host, kind);
        // A required root guarantees its plugins: what discovery reported in one is as fatal as a plugin that failed.
        const problems = this.#discovery.problems.filter(({ required }) => required);
        let report;
        try {
            report = await this.#runtime.load(host, { kind, core, scripts, modules }, context);
        }
        catch (error) {
            if (!(error instanceof PluginError) || problems.length === 0)
                throw error;
            throw new PluginError(error.required, error.failed, problems);
        }
        if (problems.length > 0)
            throw new PluginError([], report.failed, problems);
        return report;
    }
    async reload(host, built, context) {
        const kind = this.#kinds.get(host);
        if (kind === undefined)
            throw new Error("plugins.reload: the host was not loaded by this component");
        const set = await this.#set(kind, context);
        // Applied and read in one step: two reloads started together each pass the set their own build made.
        ship(set, kind, built);
        return this.#runtime.reload(host, [...set.values()], context);
    }
    step(name, host) {
        const kind = this.#kinds.get(host);
        if (kind === undefined)
            throw new Error("plugins.step: the host was not loaded by this component");
        return {
            name,
            kinds: [kind],
            reload: async (built, context) => ({
                hosts: [{ kind: "reloaded", host: name, report: await this.reload(host, built, context) }],
            }),
        };
    }
    rollout(steps, built, context) {
        return this.#rollout(steps, built, () => false, context);
    }
    /**
     * `rollout`, leaving out at each step the facets `superseded` says a newer build replaced (apply's own builds): they
     * are not shipped, and their plugins stay dirty while discovered, with a retry mark if they had none (also when a
     * step stops the rollout; a forgotten one is never dirtied again).
     */
    async #rollout(steps, built, superseded, context) {
        const done = [];
        const failed = new Set();
        const shipped = new Set();
        const left = new Set();
        for (const step of steps) {
            let hosts;
            try {
                const sets = [];
                for (const kind of step.kinds)
                    sets.push({ kind, set: await this.#set(kind, context) });
                const shipping = withoutSuperseded(built, superseded, left);
                for (const { kind, set } of sets)
                    ship(set, kind, shipping);
                hosts = (await step.reload(shipping, context)).hosts;
            }
            catch (error) {
                // Stopped: no mark clears, but a facet left out so far still needs its retry mark.
                this.#retryLeft(left);
                return { steps: done, stopped: { step: step.name, error } };
            }
            for (const kind of step.kinds)
                shipped.add(kind);
            for (const entry of hosts) {
                if (entry.kind === "reloaded")
                    for (const { plugin } of entry.report.failed)
                        failed.add(plugin);
                else if (entry.kind === "failed")
                    for (const plugin of builtOf(built, step.kinds))
                        failed.add(plugin);
            }
            done.push({ name: step.name, hosts });
        }
        // A plugin with a built kind no step shipped is not applied everywhere it runs: it stays dirty (a failed build
        // holds the watcher's retry mark). So does one whose facet a newer build superseded, while discovered.
        for (const { plugin, facet } of built.facets)
            if (!shipped.has(facet))
                failed.add(plugin);
        for (const plugin of this.#retryLeft(left))
            failed.add(plugin);
        const snapshot = this.#snapshots.get(built);
        if (snapshot !== undefined) {
            this.#watcher.applied([...snapshot.plugins.keys()].filter((name) => !failed.has(name)), snapshot);
        }
        return { steps: done, stopped: undefined };
    }
    /**
     * The plugins of the facets `left` out as superseded that discovery still has (a forgotten one is never dirtied
     * again), each given a retry mark: a plugin first discovered by the build had no mark to keep (a newer one is kept).
     */
    #retryLeft(left) {
        if (left.size === 0)
            return [];
        const facets = facetKeys(this.#discovery);
        const plugins = [...left]
            .filter(({ plugin, facet }) => facets.has(facetKey(plugin, facet)))
            .map(({ plugin }) => plugin);
        this.#watcher.retry(plugins);
        return plugins;
    }
    apply(steps, context) {
        const previous = this.#applying;
        const applied = awaitWithContext(previous, context)
            // Aborted as its turn came (the wait resolved first): rejected as a wait is, nothing built.
            .then(() => awaitWithContext(Promise.resolve(), context))
            .then(async () => {
            // Until its rollout starts the component's close ends it too: nothing rolls out after the close.
            // `withCancel` gives its context a signal.
            const own = this.#own.context.abortSignal;
            const live = withAbortSignal(own, context);
            await this.#watcher.sweep(live);
            const built = await this.build(this.state.value.dirty, live);
            own.throwIfAborted();
            // A facet of this build that a newer build replaced meanwhile (a worker's first use) is not the latest: its
            // cache entry is the newer one's, or gone with its plugin.
            const superseded = (facet) => this.#built.get(facetKey(facet.plugin, facet.facet)) !== facet;
            const result = await this.#rollout(steps, built, superseded, context);
            return { ...result, restartNeeded: await this.#watcher.changedBaseNow() };
        });
        // A caller that stopped waiting ran nothing: the next one waits for the apply before it.
        this.#applying = Promise.allSettled([previous, applied]).then(() => { });
        return applied;
    }
    watchBase(inputs) {
        return this.#watcher.recordBase(inputs);
    }
    changedBase(context) {
        return this.#watcher.changedBase(context);
    }
    async installDependencies(name, context) {
        await this.#discoverFirst(context);
        const plugin = this.#discovery.plugins.find((each) => each.name === name);
        if (plugin === undefined)
            throw new Error(`plugins.installDependencies: no plugin "${name}"`);
        await installDependencies(plugin, context, this.#options.install);
        this.#watcher.installed(name);
    }
    async installPlugin(source, root, context) {
        const roots = this.#options.roots.map((each) => (typeof each === "string" ? each : each.path));
        if (!roots.includes(root))
            throw new Error(`plugins.installPlugin: ${root} is not one of the roots`);
        const options = { ...this.#options.install, kinds: Object.keys(this.#options.kinds), roots: this.#options.roots };
        const names = await installPlugin(source, root, context, options);
        this.#watcher.added();
        return names;
    }
    close() {
        this.#watcher.close();
        this.#own.cancel(new Error("plugins: the component closed"));
    }
    /**
     * Discovers the plugins again, every root listed but an installed one (listed once, D191, D210), each call through the
     * watcher's limiter; the changes of the plugin set seen until now clear. A root whose listing found no descriptor
     * keeps its last complete listing, and its path is reported once (`compare_failed`), and the set mark stays (what it
     * stands for may be in that root); one with none yet fails the discovery (the next use tries again, D207). The component's close ends it: no call starts after it, the caller's
     * wait ends, nothing is published.
     */
    async #discover(context) {
        const seen = this.#watcher.discoverySnapshot();
        // `withCancel` gives its context a signal.
        const live = withAbortSignal(this.#own.context.abortSignal, context);
        const { listings, unread, error } = await awaitWithContext(this.#listRoots(live), live);
        // Closed as the listings came in: nothing is published.
        live.abortSignal?.throwIfAborted();
        this.#listings = listings;
        this.#discovery = mergeRootListings(listings);
        this.#discovered = true;
        // A facet no longer discovered (its plugin gone, or only its file) loses its builds, those under way too: a facet
        // added again is built anew, never served an old build.
        const facets = facetKeys(this.#discovery);
        for (const keys of [this.#built.keys(), this.#latest.keys()]) {
            for (const key of keys) {
                if (facets.has(key))
                    continue;
                this.#built.delete(key);
                this.#latest.delete(key);
            }
        }
        // A root without an answer may hold the change the set mark stands for: it stays (D207).
        this.#watcher.know(this.#discovery, unread.length === 0 ? seen : undefined);
        if (unread.length > 0)
            this.#options.onError({ kind: "compare_failed", paths: unread, error });
    }
    /**
     * Every root's listing for a discovery in `context` (D207): the last complete one of a root whose listing found no
     * descriptor, its path in `unread`; rejects when such a root has none yet.
     */
    async #listRoots(context) {
        const io = discoveryIo((call) => this.#watcher.reads.perform(call, context));
        const options = { kinds: Object.keys(this.#options.kinds) };
        const listings = [];
        const unread = [];
        let error;
        for (const [index, root] of this.#options.roots.entries()) {
            const listed = installedRoot(root)
                ? await this.#installedListing(index, root, options, context)
                : await listPluginRoot(root, options, io, context);
            if (listed.kind === "listed") {
                listings.push(listed.discovery);
                continue;
            }
            const last = this.#listings[index];
            if (last === undefined)
                throw listed.error;
            listings.push(last);
            unread.push(listed.path);
            error = listed.error;
        }
        return { listings, unread, error };
    }
    /**
     * The listing of installed root `root` (at `index` of `roots`), made at its first use in the component's own context
     * and kept (D26, D191, D210); one that failed or found no descriptor is dropped (the next discovery lists it again).
     */
    #installedListing(index, root, options, context) {
        let made = this.#installed.get(index);
        if (made === undefined) {
            const own = this.#own.context;
            const listing = listPluginRoot(root, options, discoveryIo((call) => this.#watcher.reads.perform(call, own)), own);
            const drop = () => {
                if (this.#installed.get(index) === listing)
                    this.#installed.delete(index);
            };
            listing.then((listed) => {
                if (listed.kind === "unknown")
                    drop();
            }, drop);
            this.#installed.set(index, listing);
            made = listing;
        }
        return awaitWithContext(made, context);
    }
    /**
     * The first discovery, once: every caller until it ends waits for the same one (it runs in the component's own
     * context, each caller waiting in its own); a failed one is forgotten, the next use tries again.
     */
    #discoverFirst(context) {
        if (this.#discovered)
            return Promise.resolve();
        if (this.#first === undefined) {
            const first = this.#discover(this.#own.context);
            const forget = () => {
                if (this.#first === first)
                    this.#first = undefined;
            };
            first.then(forget, forget);
            this.#first = first;
        }
        return awaitWithContext(this.#first, context);
    }
    /**
     * `kind`'s current set, made at its first use from every discovered plugin's facet of it (built if needed). First
     * uses at once (a server's start resuming many workers) share one making: each facet is built once, not once per
     * caller. It runs in the component's own context, each caller waiting in its own: a caller going away fails only its
     * own wait. A making that failed is forgotten: the next use tries again.
     */
    async #set(kind, context) {
        const set = this.#current.get(kind);
        if (set !== undefined)
            return set;
        let making = this.#making.get(kind);
        if (making === undefined) {
            making = this.#makeSet(kind, this.#own.context);
            this.#making.set(kind, making);
            // The one writer adds only when none is there: the making settling is still the one in the map.
            const forget = () => void this.#making.delete(kind);
            making.then(forget, forget);
        }
        return awaitWithContext(making, context);
    }
    /**
     * Makes `kind`'s first set and keeps it as the current one, unless `context` (the component's) aborted meanwhile: a
     * close during the making publishes nothing, also when every build it needed was done already.
     */
    async #makeSet(kind, context) {
        await this.#discoverFirst(context);
        const plugins = this.#discovery.plugins.filter((plugin) => plugin.facets[kind] !== undefined);
        const scripts = await Promise.all(plugins.map(async (plugin) => {
            const built = this.#built.get(facetKey(plugin.name, kind)) ?? (await this.#buildOne(plugin, kind, context));
            return { plugin, built };
        }));
        context.abortSignal?.throwIfAborted();
        const set = new Map(scripts.map((script) => [script.plugin.name, script]));
        this.#current.set(kind, set);
        return set;
    }
    /**
     * Builds `plugin`'s facet of `kind`. While it is the latest build started of that facet (D122), it is kept as the
     * latest and the watcher learns what it used; built against a discovery that changed meanwhile, it is marked dirty
     * when it copied a file of a plugin that discovery no longer has. A superseded or forgotten build only returns its
     * result.
     */
    async #buildOne(plugin, kind, context) {
        const { kinds, publicPath, api } = this.#options;
        // Discovery finds facet files of the app's kinds only.
        const { platform, hostPackages } = kinds[kind];
        const options = {
            hostPackages,
            platform,
            kinds: Object.keys(kinds),
            plugins: this.#discovery.plugins,
            ...(api === undefined ? {} : { api }),
            ...(publicPath === undefined ? {} : { publicPath }),
        };
        const key = facetKey(plugin.name, kind);
        const build = ++this.#builds;
        this.#latest.set(key, build);
        const discovery = this.#discovery;
        const since = this.#watcher.building();
        let built;
        try {
            built = await buildFacet(plugin, kind, options, context);
        }
        finally {
            const latest = this.#latest.get(key) === build;
            this.#watcher.built(latest ? built : undefined, since);
            if (latest && built !== undefined)
                this.#built.set(key, built);
        }
        if (this.#latest.get(key) === build && discovery !== this.#discovery) {
            // A discovery ran while it built: a plugin it copied a file of may be gone already (`build`'s own check ran
            // before this build said what it used).
            this.#watcher.markReaders(discovery.plugins, this.#discovery.plugins);
        }
        return built;
    }
}
/**
 * Applies `built` to `set`, `kind`'s current set: its removed plugins and those rebuilt without a facet of `kind` leave
 * it, its facets of `kind` replace theirs.
 */
function ship(set, kind, built) {
    for (const name of built.removed)
        set.delete(name);
    for (const [name, plugin] of Object.entries(built.plugins))
        if (plugin.facets[kind] === undefined)
            set.delete(name);
    for (const facet of built.facets) {
        // Own properties only: a plugin may be named like one of `Object.prototype`'s (`constructor`).
        if (facet.facet === kind && Object.hasOwn(built.plugins, facet.plugin)) {
            set.set(facet.plugin, { plugin: built.plugins[facet.plugin], built: facet });
        }
    }
}
/**
 * `built` without the facets `superseded` says a newer build replaced (each added to `left`); `built` itself when none
 * is.
 */
function withoutSuperseded(built, superseded, left) {
    const kept = built.facets.filter((facet) => {
        if (!superseded(facet))
            return true;
        left.add(facet);
        return false;
    });
    return kept.length === built.facets.length ? built : { ...built, facets: kept };
}
/** The plugins of `built` with a facet of one of `kinds`. */
function builtOf(built, kinds) {
    return built.facets.filter(({ facet }) => kinds.includes(facet)).map(({ plugin }) => plugin);
}
//# sourceMappingURL=plugins.js.map