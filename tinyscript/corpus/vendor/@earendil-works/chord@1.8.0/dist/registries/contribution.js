// One contributor's contribution to a registry (slice 8 §1): its table entry, made once per value (an older version's
// adapted once per value), followed when it is a Chord watchable, left out and reported when it fails or is refused.
import { handedOut, Source } from "../state/internal.js";
/**
 * One contributor's contribution to a registry: a plain value, or a Chord source it follows as a dependent (a change
 * marks the registry's table). Its table entry is made once per value (an older version's adapted once per value);
 * a failure or refusal leaves it out, reported once per episode.
 */
export class RegistryContribution {
    /** The registry it contributes to. */
    record;
    contributor;
    /** The registry version its contributor was built against. */
    version;
    #content;
    /** The last adaptation of an older contribution: the value and adapter it was made from, and its result. */
    #adapted;
    #entry;
    /** Left out since its last entry: failing (reported once), or refused (reported once). */
    #out = "none";
    constructor(record, contributor, version, content) {
        this.record = record;
        this.contributor = contributor;
        this.version = version;
        this.#content = content;
    }
    /** Its source changed (inside a batch): the registry's table is marked. */
    invalidate() {
        this.record.contributionChanged();
    }
    /** A retirement of its source's document changes nothing beyond the value. */
    sourceRetired() { }
    /** Starts following its source, if it has one. */
    follow() {
        const source = this.#followed();
        source?.dependents.add(this);
    }
    /** Stops following its source. */
    unfollow() {
        this.#followed()?.dependents.delete(this);
    }
    /** Its source when it changes (a constant never does). */
    #followed() {
        const content = this.#content;
        if (content.kind === "native")
            return content.source;
        return content.kind === "json" && content.source instanceof Source ? content.source : undefined;
    }
    /**
     * Its entry in a table of the provider at `version`: the same object while its value is the same; `undefined` when
     * left out (a refused version, a failing source, a throwing adapter).
     */
    entry(version, provider) {
        const adapter = this.version < version ? provider.accepts?.[this.version]?.contribution : undefined;
        if (this.version > version || (this.version < version && adapter === undefined)) {
            if (this.#out !== "refused")
                this.#refused();
            return undefined;
        }
        let value;
        try {
            const raw = this.#raw();
            value = adapter === undefined ? raw : this.#adapt(raw, adapter);
        }
        catch (error) {
            if (this.#out !== "failed")
                this.#failed(error);
            return undefined;
        }
        this.#out = "none";
        const entry = this.#entry;
        // `undefined` is a value: the entry, not its field, says whether there was one.
        if (entry !== undefined && entry.value === value)
            return entry;
        const { plugin, type } = this.contributor;
        this.#entry = { plugin, ...(type === undefined ? {} : { type }), version: this.version, value };
        return this.#entry;
    }
    /**
     * The contributed value now: a JSON source's value throws while it is failed or ended; a native source that failed
     * (a registry whose `compose` threw) keeps a last good value for its readers, but is left out here as failed.
     */
    #raw() {
        const content = this.#content;
        switch (content.kind) {
            case "plain":
                return content.value;
            case "json":
                return content.source.value;
            case "native":
                return content.source.current();
        }
    }
    #adapt(raw, adapter) {
        const adapted = this.#adapted;
        if (adapted !== undefined && adapted.from === raw && adapted.adapter === adapter)
            return adapted.value;
        const value = this.record.adapt(() => adapter(raw));
        this.#adapted = { from: raw, adapter, value };
        return value;
    }
    #refused() {
        this.#out = "refused";
        const { plugin, type } = this.contributor;
        const registry = this.record.name;
        const where = type === undefined ? {} : { type };
        this.record.reportContribution({
            kind: "contribution_refused",
            registry,
            plugin,
            ...where,
            version: this.version,
        });
    }
    #failed(error) {
        this.#out = "failed";
        const { plugin, type } = this.contributor;
        const registry = this.record.name;
        const where = type === undefined ? {} : { type };
        this.record.reportContribution({
            kind: "contribution_failed",
            registry,
            plugin,
            ...where,
            error: handedOut(error),
        });
    }
}
//# sourceMappingURL=contribution.js.map