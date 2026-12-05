// A registry on a host (slice 8 §1): its provider (replaced or removed by a reload, slice 7b §3), its contributions in table order (`contribution.ts`), the table
// and its lazy composition (marked when the table changes, composed when read or followed, in the batch's
// deliveries), the reports of conflicts and failures (once per episode) and of contributions nobody serves, and the
// values its readers follow by version.
import { ChordError } from "../data/index.js";
import { invalid } from "../data/internal.js";
import { handedOut } from "../state/internal.js";
import { RegistryValueSource } from "./value.js";
const NEVER = { good: undefined, failure: undefined };
/**
 * Checks a registry provider as a setup served it (declaration policy: plugin code is bundled without type checks):
 * `compose` is a function.
 */
export function checkProvider(name, provider) {
    if (typeof provider?.compose !== "function")
        throw new Error(`registry ${name}: compose is a function`);
}
/** One registry of a host. */
export class RegistryRecord {
    name;
    #batch;
    #report;
    #provider;
    /** The contributions of live contributors, sorted by plugin, then type (a facet's first). */
    #contributions = [];
    /** The last table composed, kept so an unchanged table composes nothing. */
    #table;
    #dirty = true;
    #composition = NEVER;
    /** Set while its table is built and composed: a read then is a cycle of registries. */
    #composing = false;
    /** The conflicts the last good composition reported, by key: a conflict is reported once per episode. */
    #conflicts = new Set();
    /** The values readers follow, by version; made by the first reader of a version. */
    #values = new Map();
    /** The host's clock of unbound waits: a value of it waited for while it has none is on it. */
    clock;
    /** The contributing plugins `registry_undeclared` named last (joined); `undefined` since a provider served it. */
    #undeclared;
    constructor(name, batch, report, clock) {
        this.name = name;
        this.#batch = batch;
        this.#report = report;
        this.clock = clock;
    }
    /** The newest registry version its contributions were built against; `undefined` without contributions. */
    get newestContribution() {
        if (this.#contributions.length === 0)
            return undefined;
        return Math.max(...this.#contributions.map(({ version }) => version));
    }
    /** The provider's version; `undefined` while none serves it. */
    get providedVersion() {
        return this.#provider?.version;
    }
    /** The value readers of `version` follow. */
    value(version) {
        let value = this.#values.get(version);
        if (value === undefined) {
            value = new RegistryValueSource(this, version, this.#batch);
            this.#values.set(version, value);
        }
        return value;
    }
    /**
     * Serves the registry with `provider` at `version` (the defining plugin's facet, checked by `checkProvider` when
     * its setup ran), replacing the provider a reload changed, inside a batch: the table composes again (lazily). A
     * provider of another version keeps no last good composition of the one before: its value has the other version's
     * type, which no reader of this version may get when this version's first compose throws.
     */
    serve(version, provider) {
        if (this.#provider?.version !== version)
            this.#composition = NEVER;
        this.#provider = { version, provider };
        this.#table = undefined;
        this.#availabilityChanged();
    }
    /**
     * A reload removed the defining plugin, inside a batch: no provider serves it; its readers' values fail
     * `unavailable/undeclared` (a reader parked on it waits `not_served`), its contributions stay in the table.
     */
    unserve() {
        this.#provider = undefined;
        this.#table = undefined;
        this.#composition = NEVER;
        this.#availabilityChanged();
    }
    /** The first composition of a served registry, at `load`'s publication or a reload's commit, inside its batch. */
    composeServed() {
        if (this.#provider === undefined)
            return;
        this.start();
    }
    /**
     * After a publication's batch, or a batch where an object's contributions entered: with contributions and no
     * provider, reports `registry_undeclared` naming the contributing plugins, unless the same ones were reported since
     * a provider last served it.
     */
    reportUndeclared() {
        if (this.#provider !== undefined) {
            this.#undeclared = undefined;
            return;
        }
        if (this.#contributions.length === 0)
            return;
        const plugins = [...new Set(this.#contributions.map(({ contributor }) => contributor.plugin))];
        const key = plugins.join("\u0000");
        if (key === this.#undeclared)
            return;
        this.#undeclared = key;
        this.#report({ kind: "registry_undeclared", registry: this.name, plugins });
    }
    /** Adds a live contributor's contribution, inside a batch: the table changes. */
    add(contribution) {
        const at = this.#contributions.findIndex((other) => compareContributors(contribution, other) < 0);
        // A new list per change (contributors come and go rarely): a composition keeps the one it was built from.
        this.#contributions = this.#contributions.toSpliced(at < 0 ? this.#contributions.length : at, 0, contribution);
        contribution.follow();
        this.#invalidate();
    }
    /** Removes an ending contributor's contribution, inside a batch: the table changes. */
    remove(contribution) {
        const at = this.#contributions.indexOf(contribution);
        if (at < 0)
            return;
        this.#contributions = this.#contributions.toSpliced(at, 1);
        contribution.unfollow();
        this.#invalidate();
    }
    /** A followed contribution changed, inside a batch: the table is marked, composed when read or followed. */
    contributionChanged() {
        this.#invalidate();
    }
    /**
     * The current composition, composed now when the table changed: the value, or `compose`'s failure with the last
     * good one; `unavailable/undeclared` while no provider serves it. A read while it composes is a cycle.
     */
    start() {
        if (this.#composing)
            throw invalid("cycle", `registry ${this.name} is read while it composes`);
        if (this.#provider === undefined) {
            const error = new ChordError({
                code: "unavailable",
                reason: "undeclared",
                message: `registry ${this.name}: no plugin serves it here`,
            });
            return { kind: "failed", error, last: undefined };
        }
        if (this.#dirty)
            this.#recompose(this.#provider);
        const { good, failure } = this.#composition;
        if (failure !== undefined)
            return { kind: "failed", error: failure.error, last: good };
        // A composition without a failure has a value.
        return { kind: "value", value: good.value };
    }
    /** The contributions the current good composition was built from; `undefined` while there is none. */
    get composedFrom() {
        return this.#composition.good?.from;
    }
    /**
     * Whether every contribution of `from` (what a composition, or a mapping of it, was built from) is still in the
     * table (decision 5: one that left may have closed the native its entry held).
     */
    inTable(from) {
        const current = this.#contributions;
        return from === current || from.every((each) => current.includes(each));
    }
    /** The adapter mapping the composed value back for readers of `version`; `undefined` when there is none. */
    valueAdapter(version) {
        return this.#provider?.provider.accepts?.[version]?.value;
    }
    /** Runs an adapter of the provider as a pure compute, counted. */
    adapt(adapter) {
        this.#batch.count("chord.registry.adapts");
        return this.#batch.compute(adapter);
    }
    /** Reports a contribution left out (`contribution_failed`, `contribution_refused`; the caller keeps the episode). */
    reportContribution(error) {
        this.#report(error);
    }
    /** Reports a throw of `compose` or of a value adapter (`registry_failed`; the caller keeps the episode). */
    failed(error) {
        this.#report({ kind: "registry_failed", registry: this.name, error: handedOut(error) });
    }
    /**
     * The host closed: the contributions stop following their sources, the values end (a value kept by a reader still
     * reads the last composition).
     */
    close() {
        for (const contribution of this.#contributions)
            contribution.unfollow();
        this.#contributions = [];
        this.#table = undefined;
        this.#dirty = false;
        for (const value of this.#values.values())
            value.close();
        this.#values.clear();
    }
    /**
     * A provider came, went or changed its version: every version's value is marked, whether or not its dependents
     * read it since the last change. A read that found no provider, or one of another version, composed nothing, so
     * the table may still be dirty, and a dirty table only lists (`#invalidate`): its readers would never learn of it.
     */
    #availabilityChanged() {
        this.#dirty = true;
        for (const value of this.#values.values())
            value.recomposed();
    }
    /**
     * The table changed: every version's value is marked and listed (each lists itself once per batch); while it is
     * not composed since an earlier change, only listed (its dependents are marked already).
     */
    #invalidate() {
        if (this.#dirty) {
            for (const value of this.#values.values())
                value.relisted();
            return;
        }
        this.#dirty = true;
        for (const value of this.#values.values())
            value.recomposed();
    }
    /**
     * Builds the table and composes it, unless it is the last one composed, entry for entry (`compose` is pure). A
     * throw is a failure episode: reported once, the last good composition kept while every contribution it was built
     * from is still in the table (decision 5: one whose contributor ended may hold a closed native); conflicts are
     * reported once per episode, as their message and plugins.
     */
    #recompose({ version, provider }) {
        this.#dirty = false;
        this.#composing = true;
        try {
            const table = this.#build(version, provider);
            if (table === this.#table && this.#composition !== NEVER)
                return;
            this.#table = table;
            const conflicts = new Map();
            const context = {
                report: (conflict) => conflicts.set(`${conflict.message}\u0000${conflict.plugins.join("\u0000")}`, conflict),
            };
            let value;
            try {
                this.#batch.count("chord.registry.composes");
                value = this.#batch.compute(() => provider.compose(table, context));
            }
            catch (error) {
                if (this.#composition.failure === undefined)
                    this.failed(error);
                const { good } = this.#composition;
                this.#composition = {
                    good: good !== undefined && this.inTable(good.from) ? good : undefined,
                    failure: { error },
                };
                return;
            }
            this.#composition = { good: { value, from: this.#contributions }, failure: undefined };
            for (const [key, conflict] of conflicts) {
                if (this.#conflicts.has(key))
                    continue;
                this.#report({ kind: "registry_conflict", registry: this.name, ...conflict });
            }
            this.#conflicts = new Set(conflicts.keys());
        }
        finally {
            this.#composing = false;
        }
    }
    /** The table of the live contributions now; the last one itself when every entry is the same object. */
    #build(version, provider) {
        const previous = this.#table;
        const table = [];
        let same = previous !== undefined;
        for (const contribution of this.#contributions) {
            const entry = contribution.entry(version, provider);
            if (entry === undefined)
                continue;
            if (same && previous[table.length] !== entry)
                same = false;
            table.push(entry);
        }
        return same && previous.length === table.length ? previous : table;
    }
}
/** Table order: by plugin name, then type, a facet (no type) first; code point order, never load order. */
function compareContributors(a, b) {
    const left = a.contributor;
    const right = b.contributor;
    if (left.plugin !== right.plugin)
        return left.plugin < right.plugin ? -1 : 1;
    const leftType = left.type ?? "";
    const rightType = right.type ?? "";
    if (leftType === rightType)
        return 0;
    return leftType < rightType ? -1 : 1;
}
//# sourceMappingURL=record.js.map