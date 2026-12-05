// The plugin runtime (slice 10 §3, D11): loading and reloading hosts with shipped scripts, without building (no
// esbuild, no watcher), so a worker evaluates what the server built. Per host it keeps the facet loaded for every plugin
// and passes the host its complete set at each reload: unchanged plugins (the same digest) as the same facet objects,
// removed ones (loaded, not shipped) left out; a plugin whose build or evaluation failed keeps its loaded facet (left
// out at startup) and is reported with the host's report; at startup one of a required root (the app's own) rejects the
// load once the host's load settled. The plugins component (`createPlugins`) uses one.
import { setFlagsFromString } from "node:v8";
import { LoadedFacets } from "../../surfaces/loaded.js";
import { evaluateFacet } from "./evaluate.js";
/**
 * `load`'s rejection when a required root did not deliver its plugins: some failed (their build, evaluation or setup),
 * or discovery reported problems in it (a missing root, an invalid `package.json`, a name another root has). The host's
 * load settled (the others are loaded); the app decides what follows (stopping, mostly). `failed` is the whole
 * report's list.
 */
export class PluginError extends Error {
    /** The required plugins that failed, and why. */
    required;
    /** Every plugin the load left out, required or not. */
    failed;
    /** What discovery reported in required roots. */
    problems;
    constructor(required, failed, problems = []) {
        const named = [
            ...required.map(({ plugin, error }) => `"${plugin}": ${error instanceof Error ? error.message : String(error)}`),
            ...problems.map(({ path, error }) => `${path}: ${error}`),
        ];
        super(`required plugin failed at load: ${named.join("; ")}`);
        this.name = "PluginError";
        this.required = required;
        this.failed = failed;
        this.problems = problems;
    }
}
/**
 * Creates a plugin runtime: turns V8's compilation cache off (once per process: each distinct evaluated script would
 * stay cached).
 */
export function createPluginRuntime() {
    if (!cacheOff) {
        setFlagsFromString("--no-compilation-cache");
        cacheOff = true;
    }
    return new Runtime();
}
/** Whether this process turned V8's compilation cache off already. */
let cacheOff = false;
class Runtime {
    /** Each loaded host's plugins and modules, held as long as the host is. */
    #hosts = new WeakMap();
    async load(host, options, context) {
        const { modules, scripts } = options;
        const entries = scripts.map((script) => entryOf(script, modules));
        const { loaded, report } = await LoadedFacets.load(host, options.core, entries, context);
        this.#hosts.set(host, { loaded, modules });
        const required = new Set(scripts.filter(({ plugin }) => plugin.required).map(({ plugin }) => plugin.name));
        const fatal = report.failed.filter(({ plugin }) => required.has(plugin));
        if (fatal.length > 0)
            throw new PluginError(fatal, report.failed);
        return report;
    }
    reload(host, scripts, context) {
        const state = this.#stateOf(host, "reload");
        const entries = scripts.map((script) => entryOf(script, state.modules));
        return state.loaded.reload(host, entries, context);
    }
    runs(host) {
        return this.#stateOf(host, "runs").loaded.digests();
    }
    /** `host`'s plugins and modules, as `load` kept them; `call` names the method a host never loaded fails in. */
    #stateOf(host, call) {
        const state = this.#hosts.get(host);
        if (state === undefined)
            throw new Error(`plugins.${call}: the host was not loaded by this runtime`);
        return state;
    }
}
/** `script` as one plugin of a complete set: its digest, and its evaluation with `modules` when it is new. */
function entryOf({ plugin, built }, modules) {
    return {
        name: plugin.name,
        digest: built.kind === "script" ? built.digest : undefined,
        prepare: () => prepare(plugin, built, modules),
    };
}
/** `built` evaluated for `plugin` with `modules`, or why not: its build failed, or its evaluation threw. */
function prepare(plugin, built, modules) {
    if (built.kind === "failed") {
        const message = `plugin "${plugin.name}": its ${built.facet} facet failed to build:\n${built.errors.join("\n")}`;
        return { kind: "failed", error: new Error(message) };
    }
    try {
        const facet = evaluateFacet(built, { hostPackages: modules, plugin });
        return { kind: "facet", facet, digest: built.digest };
    }
    catch (error) {
        return { kind: "failed", error };
    }
}
//# sourceMappingURL=runtime.js.map