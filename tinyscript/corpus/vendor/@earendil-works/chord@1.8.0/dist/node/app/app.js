// `startServer` (slice 13 §1, §5; decisions "The app kit, point 1" to "point 5"): the server of an app built with the kit.
// It lays out the data directory, opens the server's store, creates the server host, the HTTP component and one
// workers component per worker kind, the plugins component over the app's required root and the user's root, loads
// the server's plugins with the kit's own facets (the start-data object, sign-ins, the owner link, pairing, files),
// and gives the app the controls it needs: the owner link, `applyChanges`, installs, export, import and delete per
// address (the worker's data and the server's records and rows belonging to the address).
// After the listen, off the start's path, it builds the bases (the surfaces' base bundles, each worker kind's worker
// base) and records the base code the `base` mark compares: a change of any of it asks for a restart, the marks'
// `base` and `applyChanges` name the files (decision "A base change answers restart needed").
import { randomUUID } from "node:crypto";
import { createReadStream, createWriteStream } from "node:fs";
import { mkdtemp, rename, rm } from "node:fs/promises";
import { dirname, join, resolve, sep } from "node:path";
import { pipeline } from "node:stream/promises";
import { awaitWithContext, withAbortSignal, withCancel, withoutAbortSignal, } from "../../context/index.js";
import { hostKind } from "../../contracts/index.js";
import { isChordError } from "../../data/index.js";
import { principalKey, samePrincipal } from "../../data/principal.js";
import { createHost } from "../../host/index.js";
import { isJsonValue } from "../../json.js";
import { openNodeSqliteDatabase } from "../../sqlite/node.js";
import { decodeJsonl, encodeJsonl, openStore, sqliteBackend } from "../../store/index.js";
import { localeChoiceFacet, themeChoiceFacet, themesFacet, translationsFacet } from "../../surfaces/index.js";
import { telemetryIngestFacet } from "../../telemetry-ingest/index.js";
import { createHttp } from "../http/index.js";
import { createPlugins, } from "../plugins/index.js";
import { editedSince, nodeBaseInputs, processConditions, tuiSurface, WEB_PREFIX, webSurface, } from "../surfaces/index.js";
import { createWorkers, processLock, } from "../workers/index.js";
import { ARCHIVE_FORMAT, exists, packData, unpackStaging } from "./archive.js";
import { addressParam, HostData } from "./data.js";
import { filesFacet } from "./files.js";
import { appInfoFacet } from "./info.js";
import { createLayout, defaultDataDir, openDataDir, privateStore, workerDirectory } from "./layout.js";
import { OWNER_PATH, OwnerLink, ownerFacet, ownerTokenFile } from "./owner.js";
import { Pairings, pairingFacet } from "./pairing.js";
import { secretFile } from "./secrets.js";
import { createSignIns } from "./sign-ins.js";
/** The server's host kind: the kit's server host is `Server()`. */
export const Server = hostKind("server");
/**
 * Starts the app's server (§1): resolves once its plugins are loaded and it listens. A failing plugin of the app's
 * root (or a problem discovery reports there) rejects with the plugins component's `PluginError`, everything closed.
 * The bases are built right after the listen, from the files as they are then (`basesBuilt`): a page request waits
 * for its surface's, a worker start for its kind's.
 */
export async function startServer(options, context) {
    checkOwner(options.principal.owner, options.principal.server, context);
    const { layout, cookieSecret, store, lock } = await openServer(resolve(options.dataDir ?? defaultDataDir(options.name)), context);
    const { onError, api, limits = {} } = options;
    const signIns = createSignIns(cookieSecret, { maxEphemeral: limits.ephemeralSignIns });
    const { telemetry, principalAttributes } = options;
    const host = createHost({
        address: Server(),
        principal: options.principal.server,
        store,
        telemetry,
        ...(principalAttributes === undefined ? {} : { principalAttributes }),
        ...options.timeouts,
        onError: (error) => onError({ kind: "host", error }),
    });
    const http = createHttp(host, {
        listen: options.listen ?? { host: "127.0.0.1", port: 0 },
        links: { path: "/chord", opened: signIns.opened },
        telemetry,
        onError: (error) => onError({ kind: "http", error }),
    }, context);
    const plugins = createPlugins({
        roots: [builtInRoot(options.root), layout.plugins],
        api: { name: api.name, versions: api.versions },
        kinds: Object.fromEntries(Object.entries(options.kinds).map(([name, kind]) => [
            name,
            { platform: kind.platform, hostPackages: hostPackagesOf(api, name, kind) },
        ])),
        install: options.install,
        // The server's own base code, hashed now; each base bundle's record is added once built (`watchBase`).
        base: (options.base ?? []).map((path) => resolve(path)),
        publicPath: `${WEB_PREFIX}assets/`,
        onError: (error) => onError({ kind: "plugins", error }),
    }, context);
    const workers = new Map();
    // The address key of each worker by its principal's key: the principal its link stamps on its telemetry batches.
    const workerHosts = new Map();
    const link = new OwnerLink();
    const { owner } = options.principal;
    const core = [
        { name: "chord.http", facet: http.facet },
        {
            name: "chord.app.info",
            facet: appInfoFacet({ dataDir: layout.dataDir, name: options.name, version: api.versions[0] ?? "", owner }),
        },
        { name: "chord.app.sign-ins", facet: signIns.facet },
        { name: "chord.app.owner", facet: ownerFacet(link, owner) },
        {
            name: "chord.app.pairing",
            facet: pairingFacet(new Pairings({ maxPending: limits.pendingPairings, perAddress: limits.pairingsPerAddress }), owner),
        },
        { name: "chord.app.files", facet: filesFacet(join(layout.server, "files"), options.files, limits.uploads) },
        { name: "chord.themes", facet: themesFacet() },
        { name: "chord.themes.choice", facet: themeChoiceFacet() },
        { name: "chord.translations", facet: translationsFacet() },
        { name: "chord.locale.choice", facet: localeChoiceFacet() },
    ];
    if (telemetry !== undefined) {
        const facet = telemetryIngestFacet({
            target: telemetry,
            // Every link of the kit's server is signed in: its pages are the app's own people's.
            admit: () => true,
            workerHost: (principal) => workerHosts.get(principalKey(principal, context)),
            principalAttributes: (principal) => host.principalAttributes(principal, context),
        });
        core.push({ name: "chord.telemetry", facet });
    }
    const surfaces = [];
    // The kit's own work after the start (the surfaces' builds, the scan of the server's code): it ends at the close.
    const own = withCancel(withoutAbortSignal(context));
    const app = new RunningApp(host, http, workers, plugins, surfaces, { store, lock, own }, layout, options);
    // What runs after the start reports nothing once the app closes (a build or scan finishing late).
    const report = (error) => {
        if (!app.closing())
            onError(error);
    };
    try {
        for (const kind of options.workers ?? []) {
            workers.set(kind.kind.kind, workersOf(host, store, kind, options, layout, plugins, workerHosts, context));
        }
        for (const surface of surfacesOf(options, plugins, own.context)) {
            surfaces.push(surface);
            core.push({ name: `chord.${surface.name}`, facet: surface.surface.facet });
        }
        await plugins.load(host, { kind: "server", core, modules: modulesOf(api, options.kinds.server) }, context);
        await ownerTokenFile(layout.ownerToken, owner, host, context);
        const listening = await http.listening(context);
        const bases = [
            ...surfaces.map(({ name, entry, surface }) => ({ name, entry, build: () => surface.build() })),
            ...(options.workers ?? []).map((kind) => ({
                name: kind.kind.kind,
                entry: kind.entry,
                build: () => workers.get(kind.kind.kind).build(),
            })),
        ];
        const compared = [];
        const built = buildBases(bases, plugins, compared, report, () => app.closing());
        const watching = watchBaseCode(plugins, built, compared, report, () => app.closing(), own.context);
        app.started(link.renew(), listening, built, watching);
    }
    catch (error) {
        await app.close(context);
        throw error;
    }
    return app;
}
/**
 * Refuses an owner the kit could not recognize or that would act as the server (a declaration policy the types cannot
 * express): sign-ins keep the owner as JSON, so a field `undefined` (or anything else not strict JSON) would never
 * match it again; the server's principal reaches every worker's kit objects.
 */
function checkOwner(owner, server, context) {
    if (!isJsonValue(owner)) {
        throw new Error("startServer: principal.owner must be strict JSON (no undefined fields, functions or class instances)");
    }
    if (samePrincipal(owner, server, context)) {
        throw new Error("startServer: principal.owner must not be the server's principal");
    }
}
/** What a base that did not build records for its entry: a hash no bytes have (changed until a restart). */
const NOT_BUILT = "not built at the start";
/**
 * Builds every base right after the listen, at once, from the files as they are now (owner decision "A": nothing is
 * kept between starts; the server answers meanwhile, each request needing a base waits for it). A built base's record
 * is added to what `plugins` compares (its first comparisons pushed to `compared`); a failed one is reported
 * (`base_build`) and the server runs on, its entry recorded as not built (`base` names it until a restart: fixing it
 * takes one).
 * Settles once every build ended; what ends after the close is dropped.
 */
async function buildBases(bases, plugins, compared, report, closed) {
    await Promise.all(bases.map(async ({ name, entry, build }) => {
        const built = await build();
        if (closed())
            return;
        if (built.kind === "built") {
            compared.push(plugins.watchBase(built.inputs));
            return;
        }
        report({ kind: "base_build", base: name, error: built.error });
        compared.push(plugins.watchBase(new Map([[resolve(entry), NOT_BUILT]])));
    }));
}
/**
 * Adds the server's own code to what `plugins` compares, once the bases are built (`built`; the scan's reads would
 * contend with the builds the first requests wait for): the static graph of its entry (the start script;
 * `nodeBaseInputs`, in the base child, killed when `context`, the kit's own, ends at the close; a file changed since
 * the process started is recorded as differing, `editedSince`). Best effort: a failed scan is reported (`server_scan`)
 * and that code not compared. An entry under `node_modules` is installed code (an npm-installed app, a test runner),
 * never compared. Settles once every record's first comparison did (the bases' in `compared` too: `base` knows them
 * all).
 */
async function watchBaseCode(plugins, built, compared, report, closed, context) {
    await built;
    if (closed())
        return;
    const entry = process.argv[1];
    if (entry !== undefined && !entry.split(sep).includes("node_modules")) {
        const conditions = processConditions(process.execArgv, process.env.NODE_OPTIONS);
        const scanned = await nodeBaseInputs(entry, conditions, context).then((inputs) => inputs, (error) => {
            if (!closed())
                report({ kind: "server_scan", error });
        });
        if (closed())
            return;
        if (scanned !== undefined)
            compared.push(plugins.watchBase(editedSince(scanned, performance.timeOrigin)));
    }
    await Promise.all(compared);
}
/** The app's client surfaces, in order: the web's, the terminal's (their base bundles built after the listen). */
function surfacesOf(options, plugins, context) {
    const surfaces = [];
    const { web, tui } = options;
    if (web !== undefined)
        surfaces.push({ name: "web", entry: web.entry, surface: webSurface({ ...web, plugins }, context) });
    if (tui !== undefined)
        surfaces.push({ name: "tui", entry: tui.entry, surface: tuiSurface({ ...tui, plugins }, context) });
    return surfaces;
}
/** How long a second server waits for the data directory's lock before it is refused. */
const SERVER_LOCK_MS = 1000;
/**
 * The server's own part of the data directory `path`: its lock (one server per data directory, by its real path: a
 * second one, also through a symbolic link, would share its stores and secrets), the layout made private, the cookie
 * secret and the server's store; the lock released when the rest fails.
 */
async function openServer(path, context) {
    const dataDir = await openDataDir(path);
    const waited = AbortSignal.timeout(SERVER_LOCK_MS);
    const lock = await processLock(`chord-app:${dataDir}`, withAbortSignal(waited, context)).catch((error) => {
        throw waited.aborted ? new Error(`startServer: another server runs on ${dataDir}`) : error;
    });
    try {
        const layout = await createLayout(dataDir);
        const cookieSecret = await secretFile(layout.cookieSecret);
        await privateStore(layout.serverStore);
        const store = await openStore(sqliteBackend(await openNodeSqliteDatabase(layout.serverStore)), context);
        return { layout, cookieSecret, store, lock };
    }
    catch (error) {
        await lock.release();
        throw error;
    }
}
/** The built-in root `root` names (`AppOptions.root`): required, absolute, `installed` as the app marks it. */
function builtInRoot(root) {
    const { path, installed } = typeof root === "object" ? root : { path: root ?? "plugins", installed: false };
    return { path: resolve(path), required: true, installed: installed === true };
}
/** The host packages of kind `name`: the API's shared and per-kind module of every version, and its packages. */
function hostPackagesOf(api, name, kind) {
    const modules = api.versions.flatMap((version) => [`${api.name}/${version}`, `${api.name}/${version}/${name}`]);
    return [...modules, ...Object.keys(kind.packages ?? {})];
}
/** This process's modules for a kind: the API's and the kind's packages. */
function modulesOf(api, kind) {
    return { ...api.modules, ...kind?.packages };
}
/**
 * The workers component of one worker kind (its base built after the listen, into the kind's directory under
 * `cache/workers/`): started with the kit's part of the start data beside the app's.
 */
function workersOf(host, store, kind, options, layout, plugins, workerHosts, context) {
    const { dataDir } = layout;
    const facet = kind.facet ?? "worker";
    // `AppOptions` admits worker kinds only with `principal.worker`.
    const worker = options.principal.worker;
    const { server } = options.principal;
    return createWorkers(host, 
    // A host kind of the app: any params; its addresses come back from its route as the kit hands them on.
    kind.kind, {
        kind: facet,
        entry: kind.entry,
        ...(kind.execArgv === undefined ? {} : { execArgv: kind.execArgv }),
        ...(kind.env === undefined ? {} : { env: kind.env }),
        baseDir: join(layout.workerBases, kind.kind.kind),
        compileCache: layout.compileCache,
        // The server's: a worker's exit is published after the commits its calls queued there.
        store,
        // The server reaches its workers' kit objects (`HostData`) whatever the app admits.
        authorize: (principal, address) => samePrincipal(principal, server, context) || kind.authorize(principal, address),
        principal: worker,
        start: async (address, ctx) => {
            const principal = worker(address);
            workerHosts.set(principalKey(principal, ctx), address.key);
            const kit = {
                dir: workerDirectory(dataDir, address),
                facet,
                // Principals are JSON (they cross links).
                principal: principal,
                server: server,
                files: { ...options.files },
                telemetry: options.telemetry !== undefined,
                ...(options.limits?.uploads === undefined ? {} : { uploads: options.limits.uploads }),
                timeouts: { ...options.timeouts },
            };
            return { kit, app: await kind.start(address, ctx) };
        },
        lock: (address) => workerLock(options.name, dataDir, address.key),
        ...(kind.idleMs === undefined ? {} : { idleMs: kind.idleMs }),
        plugins,
        onError: (error) => options.onError({ kind: "workers", error }),
    }, context);
}
/**
 * Whether a host data commit's rejection leaves its outcome unknown: the store stopped after or during `COMMIT`
 * (`unavailable/storage_failed`), so the commit may stand.
 */
function unknownOutcome(error) {
    return isChordError(error) && error.code === "unavailable" && error.reason === "storage_failed";
}
/** The process lock of the worker at `address`: its worker holds it while it runs, an export or import meanwhile. */
function workerLock(name, dataDir, key) {
    return `${name}:${dataDir}:${key}`;
}
/** How long an export or import waits for a worker's lock: past it a worker holds it (it runs or starts). */
const ADDRESS_LOCK_MS = 2000;
/** The host of the owner link for the address listened on: loopback for a wildcard, an IPv6 address in brackets. */
function linkHost(host) {
    if (host === "0.0.0.0" || host === "")
        return "127.0.0.1";
    if (host === "::")
        return "[::1]";
    return host.includes(":") ? `[${host}]` : host;
}
class RunningApp {
    host;
    http;
    workers;
    plugins;
    dataDir;
    ownerTokenFile;
    #component;
    /** The client surfaces, filled before the server's load. */
    #surfaces;
    #store;
    #lock;
    /** Ends the kit's own work after the start (the surfaces' builds, the scan of the server's code). */
    #own;
    #options;
    #link = "";
    /** The bases' builds after the start (`buildBases`). */
    #building = Promise.resolve();
    /** The recording of the base code after the start (`watchBaseCode`). */
    #scanning = Promise.resolve();
    /** The base code is recorded (`#scanning` settled): an apply waits for nothing more. */
    #scanned = false;
    #closing;
    constructor(host, http, workers, plugins, surfaces, server, layout, options) {
        this.host = host;
        this.http = http;
        this.workers = workers;
        this.#component = plugins;
        this.#surfaces = surfaces;
        this.#store = server.store;
        this.#lock = server.lock;
        this.#own = server.own;
        this.#options = options;
        this.dataDir = layout.dataDir;
        this.ownerTokenFile = layout.ownerToken;
        this.plugins = {
            state: plugins.state,
            install: (source, context) => plugins.installPlugin(source, layout.plugins, context),
            component: plugins,
        };
    }
    /**
     * The start finished: the owner link's token and the address it names (the one listened on), the bases' builds and
     * the recording of the base code under way (`basesBuilt`, `baseWatched`).
     */
    started(token, listening, building, scanning) {
        this.#link = `http://${linkHost(listening.host)}:${listening.port}${OWNER_PATH}#${token}`;
        this.#building = building;
        this.#scanning = scanning;
        void scanning.then(() => {
            this.#scanned = true;
        });
    }
    ownerLink() {
        return this.#link;
    }
    get basesBuilt() {
        return this.#building;
    }
    get baseWatched() {
        return this.#scanning;
    }
    get web() {
        return this.#surfaceBase("web");
    }
    get tui() {
        return this.#surfaceBase("tui");
    }
    /** The surface `name`'s base hash once built, when the app has that surface. */
    #surfaceBase(name) {
        const found = this.#surfaces.find((each) => each.name === name);
        if (found === undefined)
            return undefined;
        const { built } = found.surface;
        return { base: built?.kind === "built" ? built.base : undefined };
    }
    async applyChanges(context) {
        // The answer covers the base code the start records (its bases' records and the scan): an apply during that
        // recording waits for it, bounded by the caller and the close; the start itself waits for nothing. Once recorded,
        // nothing is waited for (no signal joined per apply). `withCancel` gives its context a signal.
        if (!this.#scanned)
            await awaitWithContext(this.#scanning, withAbortSignal(this.#own.context.abortSignal, context));
        // One build and rollout at a time (`Plugins.apply`): the server, every worker kind, then the clients.
        const steps = [
            this.#component.step("server", this.host),
            ...[...this.workers].map(([name, each]) => each.step(name)),
            ...this.#surfaces.map(({ name, surface }) => surface.step(name)),
        ];
        return this.#component.apply(steps, context);
    }
    async exportData(address, path, context) {
        const workers = this.#workersOf(address);
        const manifest = this.#manifest(address);
        const target = resolve(path);
        // The server's part first, staged beside the archive: the worker or `packData` packs it with the rest.
        const staging = await mkdtemp(join(dirname(target), ".chord-server-"));
        const server = join(staging, "server.archive");
        try {
            const parts = encodeJsonl(this.host.exportHostData(address, context));
            await pipeline(parts, createWriteStream(server, { mode: 0o600 }));
            await this.#exportWorker(workers, address, manifest, server, target, context);
        }
        finally {
            await rm(staging, { recursive: true, force: true });
        }
    }
    /** Packs the worker's data with the server's part `server` at `target`, by the running worker or under its lock. */
    async #exportWorker(workers, address, manifest, server, target, context) {
        // Running: the worker packs its own store. Else the lock, unless a worker starts first: then ask it.
        for (let attempt = 1;; attempt++) {
            if (workers.state.value[address.key]?.status === "running") {
                const data = await this.host.get(HostData, { address: addressParam(address) }, context);
                try {
                    await data.exportTo({ path: target, manifest: JSON.stringify(manifest), server }, context);
                }
                finally {
                    data.release();
                }
                return;
            }
            const lock = await this.#workerLock(address, context);
            if (lock !== undefined) {
                try {
                    await packData(workerDirectory(this.dataDir, address), manifest, server, target, context);
                }
                finally {
                    await lock.release();
                }
                return;
            }
            if (attempt === 5)
                throw new Error(`exportData: the worker at ${address.key} keeps starting; try again`);
        }
    }
    async importData(archive, address, context, options = {}) {
        this.#workersOf(address);
        const { name, limits = {} } = this.#options;
        const existing = options.existing ?? "refuse";
        const accept = (manifest) => {
            // A trust boundary: an archive from anywhere.
            if (manifest?.format !== ARCHIVE_FORMAT)
                throw new Error(`importData: not a format ${ARCHIVE_FORMAT} archive`);
            if (manifest.app !== name)
                throw new Error(`importData: an archive of "${manifest.app}", not "${name}"`);
            if (manifest.address?.kind !== address.kind) {
                throw new Error(`importData: an archive of a ${String(manifest.address?.kind)}, not a ${address.kind}`);
            }
        };
        const dir = workerDirectory(this.dataDir, address);
        await this.#underLock(address, "importData", "has data (its worker runs)", context, async () => {
            if (existing === "refuse" && (await exists(dir))) {
                throw new Error(`importData: ${dir} exists already (an address is imported once)`);
            }
            // (1) Unpacked whole into staging: nothing changed yet.
            const bounds = { bytes: limits.importBytes, entries: limits.importEntries };
            const { staging } = await unpackStaging(resolve(archive), dirname(dir), accept, bounds, context);
            const aside = existing === "replace" && (await exists(dir)) ? `${dir}.aside-${randomUUID()}` : undefined;
            let placed = false;
            const undo = async () => {
                await rm(placed ? dir : staging, { recursive: true, force: true });
                if (aside !== undefined && (await exists(aside)))
                    await rename(aside, dir);
            };
            try {
                // (2) The old directory aside, (3) the new one in place.
                if (aside !== undefined)
                    await rename(dir, aside);
                await rename(staging, dir);
                placed = true;
                // (4) The server's part, the one commit, last.
                const parts = decodeJsonl(createReadStream(join(dir, "server.archive")));
                await this.host.importHostData(parts, context, { address, existing });
            }
            catch (error) {
                if (unknownOutcome(error)) {
                    // It may have committed: undoing could pair the old directory with the new server data.
                    throw new Error(`importData: ${address.key}: the server's commit has an unknown outcome; nothing was undone (the ` +
                        `new directory is in place${aside === undefined ? "" : `, the old one at ${aside}`}). Run the ` +
                        `import again with existing: "replace" once the server's store is back.`, { cause: error });
                }
                await undo();
                throw error;
            }
            // Committed: what is left over is harmless, so these never fail the import.
            await rm(join(dir, "server.archive"), { force: true }).catch(() => { });
            if (aside !== undefined)
                await rm(aside, { recursive: true, force: true }).catch(() => { });
        });
    }
    async deleteData(address, context) {
        this.#workersOf(address);
        const dir = workerDirectory(this.dataDir, address);
        await this.#underLock(address, "deleteData", "runs; stop its worker first", context, async () => {
            // The server's part first (the one commit); a crash before the directory goes leaves it orphaned (nothing
            // refers to it) and a repeated `deleteData` removes it.
            await this.host.deleteHostData(address, context);
            await rm(dir, { recursive: true, force: true });
        });
    }
    /** Runs `work` under the worker's lock of `address` (refused while its worker runs: `<what>: <key> <held>`). */
    async #underLock(address, what, held, context, work) {
        const lock = await this.#workerLock(address, context);
        if (lock === undefined)
            throw new Error(`${what}: ${address.key} ${held}`);
        try {
            await work();
        }
        finally {
            await lock.release();
        }
    }
    /** The process lock of the worker at `address` (the one its worker takes at start), or `undefined` while held. */
    async #workerLock(address, context) {
        const waited = AbortSignal.timeout(ADDRESS_LOCK_MS);
        try {
            return await processLock(workerLock(this.#options.name, this.dataDir, address.key), withAbortSignal(waited, context));
        }
        catch (error) {
            if (waited.aborted)
                return undefined;
            throw error;
        }
    }
    close(context) {
        this.#closing ??= this.#close(context);
        return this.#closing;
    }
    /** The workers of `address`'s kind. */
    #workersOf(address) {
        const workers = this.workers.get(address.kind);
        if (workers === undefined)
            throw new Error(`app: no worker kind "${address.kind}"`);
        return workers;
    }
    /** The manifest of `address`'s archive. */
    #manifest(address) {
        const { name, api } = this.#options;
        return {
            format: ARCHIVE_FORMAT,
            app: name,
            api: api.versions[0] ?? "",
            address: { kind: address.kind, key: address.key },
        };
    }
    /** Whether the app is closing or closed: what runs after the start stops there. */
    closing() {
        return this.#closing !== undefined;
    }
    /**
     * The close, in order: the kit's own work (the context the surfaces were made with and the scan runs in: a surface's
     * build or the scan under way ends, its child killed, before HTTP drains the requests waiting for it, which answer
     * 503), HTTP (it drains requests the host's close would seal), workers, host, store, the plugins' watcher, then the
     * data directory's lock. What the recording of the base code finishes after the close is dropped.
     */
    async #close(context) {
        this.#own.cancel(new Error("app: closed"));
        await this.http.close(context);
        for (const workers of this.workers.values())
            await workers.close(context);
        await this.host.close(context);
        await this.#store.close(context);
        this.#component.close();
        await this.#lock.release();
    }
}
//# sourceMappingURL=app.js.map