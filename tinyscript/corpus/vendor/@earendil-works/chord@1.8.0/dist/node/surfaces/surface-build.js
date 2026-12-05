// A client surface's build (owner decision "A" on startup cost): its base bundle and its kind's first published set,
// made off the server's start: the kit starts it right after the server listens, and every request for the page or a
// surface file waits for it (and starts it when nothing did). A base that does not build fails only what needs it:
// those requests answer 503, the server runs on. Built from the real files at every start; a change of a file it read
// asks for a restart (decision "A base change answers restart needed": the app records `inputs` with
// `Plugins.watchBase`). What the scripts objects show (building, then each set) is followed, never pushed.
import { awaitWithContext, BACKGROUND_CONTEXT, withCancel } from "../../context/index.js";
import { buildBase } from "./bundle.js";
import { PublishedScripts } from "./published.js";
import { served } from "./served.js";
/** What the scripts objects show until the first set is published. */
const BUILDING = { kind: "building" };
/** A surface's base bundle and first set, built once, after the server's load. */
export class SurfaceBuild {
    #platform;
    #prefix;
    #options;
    /** The surface's lifetime: its close (or its context's abort) ends the build, its child killed. */
    #own;
    #building;
    #outcome;
    /** What the scripts objects show, and the observers following it (`attach`). */
    #state = BUILDING;
    #observers = new Set();
    constructor(platform, prefix, options, context) {
        this.#platform = platform;
        this.#prefix = prefix;
        this.#options = options;
        this.#own = withCancel(context);
    }
    /** How the build ended, once it did. */
    get built() {
        return this.#outcome === undefined ? undefined : publicOutcome(this.#outcome);
    }
    /**
     * Builds the base bundle and publishes the kind's first set (its plugins' facets built on first use), once (after
     * the server's load: the scripts objects must be served). Shared by every waiter, so no caller's abort ends it (the
     * surface's close does). Never rejects: its outcome.
     */
    async build() {
        return publicOutcome(await this.#ready());
    }
    /** The response for a file of the built surface (its base bundle's, a published set's), 503 when the build failed. */
    async file(path) {
        const outcome = await this.#ready();
        if (outcome.kind === "failed")
            return { kind: "error", status: 503 };
        return served(outcome.base.files.get(path) ?? outcome.published.file(path));
    }
    /** The built parts for a request (the build started when nothing did), `undefined` when it failed. */
    async parts() {
        const outcome = await this.#ready();
        return outcome.kind === "built" ? outcome : undefined;
    }
    /** Follows what the scripts objects show (`self.follow`): building, then each set published. */
    attach = async (observer) => {
        this.#observers.add(observer);
        return { value: this.#state, detach: () => void this.#observers.delete(observer) };
    };
    /**
     * The rollout step publishing the kind's current set as the rollout applied it, after the build: a failed build
     * fails the step's one host (`name`), whose plugins stay dirty; the rollout's abort ends its wait for the build (the
     * step rejects, the rollout stops there; the build goes on).
     */
    step(name) {
        return {
            name,
            kinds: [this.#options.kind],
            reload: async (_built, context) => {
                const { plugins, kind } = this.#options;
                // Read as the rollout applied its build, before the wait below lets another rollout change the set.
                const current = plugins.current(kind);
                const outcome = await awaitWithContext(this.#ready(), context);
                if (outcome.kind === "failed")
                    return { hosts: [{ kind: "failed", host: name, error: outcome.error }] };
                const scripts = current ?? (await plugins.scripts(kind, context));
                const { plugins: changed, failed } = outcome.published.publish(scripts);
                this.#show(outcome.published.set);
                return { hosts: [{ kind: "reloaded", host: name, report: { plugins: changed, failed, objects: [] } }] };
            },
        };
    }
    /** Ends the surface's own work: a build under way stops, its child killed. */
    close() {
        this.#own.cancel(new Error("chord: the surface closed"));
        this.#observers.clear();
    }
    /** The build, started once. */
    #ready() {
        this.#building ??= this.#run().then((outcome) => {
            this.#outcome = outcome;
            return outcome;
        });
        return this.#building;
    }
    /** Builds the base bundle (in the base child), takes the kind's current set as the first and publishes it. */
    async #run() {
        const { kind, entry, resolution, plugins } = this.#options;
        const context = this.#own.context;
        try {
            // The kind's plugins build here while the base builds in its own process.
            const scripts = plugins.scripts(kind, context);
            scripts.catch(() => { });
            const base = await buildBase(entry, this.#platform, this.#prefix, resolution, context);
            const published = new PublishedScripts(this.#prefix, base.hash);
            published.publish(await scripts);
            this.#show(published.set);
            return { kind: "built", base, published };
        }
        catch (error) {
            return { kind: "failed", error };
        }
    }
    /** Shows `set` to the scripts objects, unless they show it already. */
    #show(set) {
        if (this.#state.kind === "built" && this.#state.set === set)
            return;
        const state = { kind: "built", set };
        this.#state = state;
        for (const observer of this.#observers) {
            observer.advance({ kind: "value", value: state, ops: [["r", state]], retired: false }, BACKGROUND_CONTEXT);
        }
    }
}
/** `outcome` as callers see it. */
function publicOutcome(outcome) {
    return outcome.kind === "built"
        ? { kind: "built", base: outcome.base.hash, inputs: outcome.base.inputs }
        : { kind: "failed", error: outcome.error };
}
//# sourceMappingURL=surface-build.js.map