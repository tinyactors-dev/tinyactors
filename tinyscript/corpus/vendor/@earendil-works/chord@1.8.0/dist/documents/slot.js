// Document slots (slice 6a §1.2): one per declared document name on its object, across the object's attempts. A slot
// holds the documents' trackers, the version and definition its values are of, what is stored of persisted ones, and
// the watches; each attempt's handles are thin views of it. This file: what every slot is, and the singleton's slot
// (the keyed one is `keyed-slot.ts`).
import { ChordError } from "../data/index.js";
import { track } from "../delta/index.js";
import { AddressSource } from "./address-source.js";
import { storedAfter } from "./persistence.js";
/**
 * The definition a slot's values are of (the one that hydrated it last; the first declaration until then): the checks
 * of a new attempt's declaration and the old handles' version fence (R15).
 */
export class SlotDefinition {
    #current;
    #hydrated = false;
    constructor(definition) {
        this.#current = definition;
    }
    /** The definition the values are of. */
    get current() {
        return this.#current;
    }
    /** The definition the values were hydrated with, `undefined` before the first hydration. */
    get hydrated() {
        return this.#hydrated ? this.#current : undefined;
    }
    /**
     * Checks a declaration of this name by a new attempt: a flipped `keyed` or `persist`, another key kind (strings or a
     * host kind), a version older than the values (old code) or the same version with another fingerprint (a schema
     * changed without a bump) throw (the attempt fails broken).
     */
    check(definition) {
        const { name, version, keyed, host, persist, fingerprint } = this.#current;
        if (definition.keyed !== keyed) {
            throw new Error(`${name}: declared ${definition.keyed ? "keyed" : "singleton"}, its documents are not`);
        }
        if (definition.host?.kind !== host?.kind) {
            const keys = (kind) => (kind === undefined ? "string keys" : `addresses of ${kind}`);
            throw new Error(`${name}: declared with ${keys(definition.host?.kind)}, its documents have ${keys(host?.kind)}`);
        }
        if (definition.persist !== persist) {
            throw new Error(`${name}: declared ${definition.persist ? "persisted" : "in memory"}, its documents are not`);
        }
        if (definition.version < version) {
            throw new Error(`${name}: version ${definition.version} is older than its documents' (${version})`);
        }
        if (definition.version === version && definition.fingerprint !== fingerprint) {
            throw new Error(`${name}: the schema changed without a version bump (version ${version})`);
        }
    }
    /** Records the hydration with `definition`. */
    hydrate(definition) {
        this.#current = definition;
        this.#hydrated = true;
    }
    /**
     * Throws `released` for a handle of `version` once the values migrated past it (old code reads no new shape), and
     * `not_ready` for a handle of a newer version until its activation migrated them (new code reads no old shape: a
     * retry's factory).
     */
    assertVersion(version) {
        const current = this.#current;
        if (version === current.version)
            return;
        const message = `${current.name}: a handle of version ${version}; the documents are at version ${current.version}`;
        if (version < current.version)
            throw new ChordError({ code: "released", reason: "version", message });
        throw new ChordError({ code: "not_ready", message: `${message} until the activation migrates them` });
    }
}
/**
 * A singleton's slot: one tracker while written, `initial()` while absent; the source its handles and members watch.
 * Persisted, it loads once per object (again after a failed load) and stays in memory while the object lives.
 */
export class SingletonSlot extends AddressSource {
    owner;
    definition;
    persisted;
    #persistence;
    /** `initial()`, taken at hydration; `undefined` before the first. */
    #initial;
    #tracker;
    /** What is stored of it (persisted); `undefined` while absent. */
    #stored;
    /** In memory: always; persisted: once loaded. */
    #loaded;
    constructor(owner, definition, persistence) {
        super(owner.batch);
        this.owner = owner;
        this.definition = new SlotDefinition(definition);
        this.#persistence = persistence;
        this.persisted = persistence === undefined ? undefined : this;
        this.#loaded = persistence === undefined;
    }
    get persistence() {
        // Only reached through `persisted`, which a persisted slot alone has.
        return this.#persistence;
    }
    get value() {
        this.owner.assertLive();
        if (this.#initial === undefined || !this.#loaded) {
            const message = `${this.definition.current.name}: read before activation`;
            throw new ChordError({ code: "not_ready", message });
        }
        return this.#tracker?.value ?? this.#initial;
    }
    /**
     * Takes the attempt's declaration `definition` (`check` accepted it): the first takes `initial()`; a newer version
     * migrates the value in memory (a persisted one stores a base with its next change) and takes `initial()` again,
     * and a value that changed reaches watches as a root replacement; the same version keeps everything.
     */
    hydrate(definition, context) {
        const from = this.definition.hydrated;
        if (from !== undefined && from.version === definition.version) {
            this.definition.hydrate(definition);
            return;
        }
        const before = from === undefined || !this.#loaded ? undefined : this.value;
        const tracker = this.#tracker === undefined || from === undefined
            ? this.#tracker
            : track(definition.migrate(this.#tracker.value, from.version, context));
        this.#initial = definition.initial(context);
        this.#tracker = tracker;
        this.definition.hydrate(definition);
        if (before !== undefined)
            this.batch.commit(() => this.replaced(), context);
    }
    /** Loads the persisted document unless it is loaded already (the caller holds the line). */
    async load(_key, context) {
        if (this.#loaded)
            return;
        const document = await this.persistence.read("", context);
        // Singletons load at activation, on the line: what the code cannot read fails the activation.
        const loaded = document === undefined ? undefined : this.persistence.decode(document, this.definition.current, context);
        if (loaded !== undefined) {
            this.#tracker = track(loaded.value);
            this.#stored = loaded.stored;
        }
        this.#loaded = true;
    }
    /** Loads the persisted document unless it is loaded already (activation, holding the line). */
    loadDeclared(context) {
        return this.load("", context);
    }
    /** A singleton has one document: its key is always `""`. */
    key(_key) {
        return "";
    }
    /** As `key`: a singleton takes no key from a handle. */
    keyOf(_key) {
        return "";
    }
    cold(_key) {
        return false;
    }
    stored(_key) {
        return this.#stored;
    }
    stage(key, change, was, writes) {
        return this.persistence.stage(key, this.definition.current, was, change, writes);
    }
    current(_key) {
        return this.#tracker;
    }
    /** The value a draft of the absent document starts from: the `initial()` taken at hydration. */
    initial(_context) {
        return this.#initial;
    }
    adopt(_key, tracker, prepared, stored) {
        // Unchecked: a step admitted before the object ended adopts after its seal (slice 6a §1.3).
        const before = this.#tracker?.value ?? this.#initial;
        tracker.adopt(prepared);
        this.#tracker = tracker;
        this.#stored = stored === undefined ? undefined : storedAfter(stored);
        this.written(before, prepared);
    }
    /** Retires the document: it reads `initial()` again, and the frame says it was retired. */
    retire(_key) {
        this.#tracker = undefined;
        this.#stored = undefined;
        this.retired(this.#initial);
    }
    /** Its object ended or no attempt declares it any more: the document goes and its watches end. */
    drop() {
        this.#tracker = undefined;
        this.#stored = undefined;
        this.endWatches();
    }
}
//# sourceMappingURL=slot.js.map