// Keyed slots (slice 6a §1.2, §4, §10, §11): the documents of one keyed name on one object, by key. In memory, every
// present document stays; persisted, a document is loaded on demand (a cold read is a job on the object's line, one
// load in flight per key, shared) and leaves memory when unpinned and idle for the retention (`residency.ts`). A key
// read through `at(key)` or a watch has its own source, which exists while the key is pinned.
import { awaitWithContext } from "../context/index.js";
import { addressOfKey, keyOfAddress } from "../contracts/internal.js";
import { ChordError } from "../data/index.js";
import { asChordError, invalid } from "../data/internal.js";
import { track } from "../delta/index.js";
import { findDocument, loadDocument } from "../store/engine.js";
import { compareText, storedText } from "../store/text.js";
import { AddressSource } from "./address-source.js";
import { storedAfter, } from "./persistence.js";
import { Resident } from "./residency.js";
import { SlotDefinition } from "./slot.js";
/** The keys `keys(ctx)` reads per page from the store. */
const KEYS_PAGE = 100;
/** A keyed slot: one resident per document in memory, one source per pinned key. */
export class KeyedSlot {
    owner;
    definition;
    persisted;
    #persistence;
    #residents = new Map();
    /** The sources of pinned keys: a key is pinned while it has one. */
    #sources = new Map();
    /** Cold loads in flight, by key: shared by every reader of the key. */
    #loads = new Map();
    /** Names a refused key (the slot's name is the same at every version): made once, not per key check. */
    #keyWhat;
    constructor(owner, definition, persistence) {
        this.owner = owner;
        this.definition = new SlotDefinition(definition);
        this.#keyWhat = `${definition.name}: key`;
        this.#persistence = persistence;
        this.persisted = persistence === undefined ? undefined : this;
    }
    get persistence() {
        // Only reached through `persisted`, which a persisted slot alone has.
        return this.#persistence;
    }
    /**
     * The value at `key`, `undefined` when absent. A document in memory is read at once (also through a sealed
     * handle); a cold persisted one is loaded on the line (refused `released` once the access's token is sealed), and
     * `context` ends only this caller's wait. An absent key is not cached (rule 20).
     */
    get(raw, access, context) {
        // Not `async`: `#get` is the one async layer; a refused key still reaches the caller as a rejection.
        try {
            return this.#get(this.key(raw), access, context);
        }
        catch (error) {
            return Promise.reject(error);
        }
    }
    /** `get` of a key that went through `key` already. */
    async #get(key, access, context) {
        this.owner.assertLive();
        this.definition.assertVersion(access.version);
        const resident = this.#resident(key);
        if (resident !== undefined) {
            this.#touch(resident);
            return resident.tracker.value;
        }
        if (this.#persistence === undefined)
            return undefined;
        await this.#loadShared(key, access.token, context);
        return this.#residents.get(key)?.tracker.value;
    }
    /**
     * The stored key of a key a handle was given (a trust boundary for JavaScript callers): a string-keyed slot's string
     * as it is (`key` applies the text rules), a host-keyed slot's address of its kind as the address's key; anything
     * else is `invalid/args`.
     */
    keyOf(key) {
        const kind = this.definition.current.host;
        // A string-keyed handle's keys are strings (its type).
        if (kind === undefined)
            return key;
        const stored = keyOfAddress(kind, key);
        if (stored === undefined)
            throw invalid("args", `${this.#keyWhat}: expected an address of ${kind.kind}`);
        return stored;
    }
    /** `keys` as a handle yields them: a host-keyed slot's decoded into addresses of its kind. */
    handleKeys(access, context) {
        const kind = this.definition.current.host;
        const keys = this.keys(access, context);
        if (kind === undefined)
            return keys;
        return (async function* () {
            for await (const key of keys)
                yield addressOfKey(kind, key);
        })();
    }
    /** The present keys in code point order: in memory, the residents; persisted, the store's, a page per line job. */
    async *keys(access, context) {
        this.owner.assertLive();
        this.definition.assertVersion(access.version);
        const persistence = this.#persistence;
        if (persistence === undefined) {
            yield* [...this.#residents.keys()].sort(compareText);
            return;
        }
        let after;
        for (;;) {
            const page = await this.owner.onLine(() => persistence.keys(after, KEYS_PAGE, context), access.token);
            yield* page;
            if (page.length < KEYS_PAGE)
                return;
            after = page.at(-1);
        }
    }
    /**
     * A watch of the document at `key`, `undefined` when absent (after a cold load); it follows the address (a
     * retirement is a frame with the `retired` flag) and pins the key until it ends.
     */
    async watch(raw, access, context) {
        const key = this.key(raw);
        if ((await this.#get(key, access, context)) === undefined)
            return undefined;
        const release = this.pin(key, context);
        // Retired between the load and now: absent.
        if (!this.#residents.has(key)) {
            release();
            return undefined;
        }
        let watch;
        try {
            // The source's values are this slot's documents.
            watch = this.#sources.get(key).openWatch(context);
        }
        catch (error) {
            release();
            throw error;
        }
        void watch.closed.then(release);
        return watch;
    }
    /**
     * Pins `key`: its source (made by the first pin) and its document stay in memory until the returned release
     * (idempotent) runs; a persisted key not in memory is loaded by the next activation load (`loadDeclared`).
     */
    pin(raw, context) {
        const key = this.key(raw);
        let source = this.#sources.get(key);
        if (source === undefined) {
            const ready = this.#persistence === undefined || this.#residents.has(key);
            source = new KeySource(this, key, this.definition.current.initial(context), ready);
            this.#sources.set(key, source);
        }
        source.pins++;
        const resident = this.#residents.get(key);
        if (resident !== undefined)
            this.owner.residency.forget(resident);
        const pinned = source;
        let released = false;
        return () => {
            if (released)
                return;
            released = true;
            if (--pinned.pins > 0 || this.#sources.get(key) !== pinned)
                return;
            this.#sources.delete(key);
            const idle = this.#residents.get(key);
            if (idle !== undefined)
                this.#touch(idle);
        };
    }
    /** Loads pinned `key` on the line unless it was loaded since it was pinned (a consumer's `at(key)`, slice 6a §12). */
    async ensure(raw, context) {
        const key = this.key(raw);
        if (this.#sources.get(key)?.ready !== false)
            return;
        await this.owner.onLine(() => this.load(key, context));
    }
    /** The source of pinned `key`. */
    source(key) {
        return this.#sources.get(this.key(key));
    }
    /**
     * `key` as the slot and the store keep it: the `str()` text rules (slice 6a §8), a lone surrogate replaced by
     * U+FFFD, NUL refused `invalid/args`. Plugin keys are a trust boundary; every entry point takes them through here,
     * so memory and the store agree on one key.
     */
    key(key) {
        return storedText(key, this.#keyWhat);
    }
    /** Loads every pinned key not loaded since it was pinned (activation, holding the line). */
    async loadDeclared(context) {
        for (const [key, source] of this.#sources)
            if (!source.ready)
                await this.load(key, context);
    }
    /**
     * Loads the document at `key` (the caller holds the line) and installs it while it is still absent from memory (a
     * commit's `adopt` always wins). A stored version newer than the code's, another fingerprint or a failing `migrate`
     * fails the owner (slice 6a §1.4) and rejects with the cause.
     */
    async load(key, context, token) {
        if (this.#residents.has(key))
            return;
        // A store error rejects as the store's (`storage_failed`, `aborted`).
        const document = await this.persistence.read(key, context);
        // The transaction was cut meanwhile: what it read may be stale already.
        if (token?.sealed === true)
            return;
        let loaded;
        try {
            loaded =
                document === undefined ? undefined : this.persistence.decode(document, this.definition.current, context);
        }
        catch (error) {
            // What the code cannot read (a failing `migrate`, whatever it throws) fails the owner.
            const failure = asChordError(error, this.owner.label);
            this.owner.fail(failure);
            throw failure;
        }
        if (loaded !== undefined && !this.#residents.has(key)) {
            const resident = new Resident(this, key, track(loaded.value), loaded.stored, this.definition.current.version);
            this.#residents.set(key, resident);
            this.#touch(resident);
        }
        const source = this.#sources.get(key);
        if (source !== undefined)
            source.ready = true;
    }
    cold(key) {
        return this.#persistence !== undefined && !this.#residents.has(key);
    }
    stored(key) {
        return this.#residents.get(key)?.stored;
    }
    stage(key, change, was, writes) {
        return this.persistence.stage(key, this.definition.current, was, change, writes);
    }
    /**
     * Takes the attempt's declaration: a newer version migrates each document in memory on its next access (persisted
     * ones store a base with their next change); the pinned keys are watched, so they migrate now, all or none, and
     * take `initial()` again.
     */
    hydrate(definition, context) {
        const from = this.definition.hydrated;
        this.definition.hydrate(definition);
        if (from === undefined || from.version === definition.version)
            return;
        const pinned = [...this.#sources.keys()].flatMap((key) => this.#residents.get(key) ?? []);
        const migrated = pinned.map((resident) => [resident, this.#migrated(resident, context)]);
        for (const [resident, tracker] of migrated) {
            resident.tracker = tracker;
            resident.version = definition.version;
        }
        this.owner.batch.commit(() => {
            for (const source of this.#sources.values())
                source.retake(definition.initial(context));
        }, context);
    }
    current(key) {
        return this.#resident(key)?.tracker;
    }
    /** The value a draft of an absent document starts from: a fresh `initial()`. */
    initial(context) {
        return this.definition.current.initial(context);
    }
    adopt(key, tracker, prepared, change) {
        const stored = change === undefined ? undefined : storedAfter(change);
        const source = this.#sources.get(key);
        const before = source?.peek();
        tracker.adopt(prepared);
        let resident = this.#residents.get(key);
        const { version } = this.definition.current;
        if (resident === undefined) {
            resident = new Resident(this, key, tracker, stored, version);
            this.#residents.set(key, resident);
        }
        else {
            resident.tracker = tracker;
            resident.stored = stored;
            resident.version = version;
        }
        if (source === undefined)
            this.#touch(resident);
        else
            source.written(before, prepared);
    }
    /** Whether the slot holds `key` in memory: a resident document or a pinned key's source (a host data change reads it). */
    holds(key) {
        return this.#residents.has(key) || this.#sources.has(key);
    }
    /**
     * What the store holds at `key` after a host data change, read through `step` (it sees the change's writes, before
     * `COMMIT`): absent, unchanged (the same record and revision as in memory), or present, decoded by the slot's
     * definition; a document the code cannot read is `failed` (adopting it fails the owner).
     */
    async readChanged(key, step, context) {
        const persistence = this.persistence;
        const record = await findDocument(step, persistence.at(key));
        if (record === undefined)
            return { kind: "absent" };
        const stored = this.#residents.get(key)?.stored;
        if (stored?.id === record.id && stored.revision === record.revision)
            return { kind: "unchanged" };
        const document = await loadDocument(step, record);
        try {
            return { kind: "present", loaded: persistence.decode(document, this.definition.current, context) };
        }
        catch (error) {
            return { kind: "failed", error: asChordError(error, this.owner.label) };
        }
    }
    /**
     * Adopts a host data change's `changed` document at `key` (inside the change's batch): a new value replaces the
     * resident (its watchers get a root replacement), an absent one retires it (a `retired` frame). An unreadable one
     * changes nothing: the caller fails the owner after the batch, and its references keep the value they had until the
     * failure detaches them.
     */
    adoptChanged(key, changed) {
        if (changed.kind === "unchanged" || changed.kind === "failed")
            return;
        const before = this.#residents.get(key);
        if (before !== undefined) {
            this.#residents.delete(key);
            this.owner.residency.forget(before);
        }
        const source = this.#sources.get(key);
        if (changed.kind === "absent") {
            if (before !== undefined)
                source?.retire();
            return;
        }
        const { value, stored } = changed.loaded;
        const resident = new Resident(this, key, track(value), stored, this.definition.current.version);
        this.#residents.set(key, resident);
        if (source === undefined) {
            this.#touch(resident);
            return;
        }
        source.ready = true;
        source.replaced();
    }
    /** Retires the document at `key` (inside the batch): out of memory, its source reads `initial()` with the flag. */
    retire(key) {
        const resident = this.#residents.get(key);
        if (resident !== undefined) {
            this.#residents.delete(key);
            this.owner.residency.forget(resident);
        }
        this.#sources.get(key)?.retire();
    }
    /** The sweep found `resident` idle past the retention: it leaves memory. */
    evict(resident) {
        if (this.#residents.get(resident.key) === resident)
            this.#residents.delete(resident.key);
    }
    /** Its object ended or no attempt declares it any more: the documents go and the keys' watches end. */
    drop() {
        for (const resident of this.#residents.values())
            this.owner.residency.forget(resident);
        this.#residents.clear();
        for (const source of this.#sources.values())
            source.end();
        this.#sources.clear();
    }
    /**
     * A cold persisted key's load, one in flight per key, on the line under the owner's context (rule 11). The load is
     * every waiter's: when it takes the line, a waiter whose handle was sealed meanwhile (its attempt failed live, the
     * object still open) is refused `released`, and with no other waiter the load does not run (rule 4).
     */
    async #loadShared(key, token, context) {
        // Also when a load is in flight: a sealed handle's cold read is refused (rule 4).
        this.owner.assertAdmitted(token);
        let load = this.#loads.get(key);
        if (load === undefined)
            load = this.#startLoad(key);
        load.tokens.add(token);
        await awaitWithContext(load.done, context);
        if (load.refused?.has(token))
            throw this.owner.released();
    }
    /** Starts the shared load of `key`; it leaves `#loads` when it settles. */
    #startLoad(key) {
        const tokens = new Set();
        const load = {
            tokens,
            refused: undefined,
            // The job runs once the line is taken, after `load` is assigned.
            done: this.owner.onLine(async () => {
                const refused = new Set([...tokens].filter(({ sealed }) => sealed));
                load.refused = refused;
                if (refused.size === tokens.size)
                    throw this.owner.released();
                await this.load(key, this.owner.context);
            }),
        };
        this.#loads.set(key, load);
        const settled = () => {
            this.#loads.delete(key);
        };
        load.done.then(settled, settled);
        return load;
    }
    /** The resident at `key`, migrated to the slot's version first when it is older (migration on access). */
    #resident(key) {
        const resident = this.#residents.get(key);
        if (resident === undefined || resident.version === this.definition.current.version)
            return resident;
        const tracker = this.#migrated(resident, this.owner.context);
        resident.tracker = tracker;
        resident.version = this.definition.current.version;
        return resident;
    }
    /**
     * `resident`'s value migrated from its version to the slot's (checked, R8). A throwing `migrate` fails the live
     * owner `broken` (slice 6a §1.4) and throws the failure (an activation fails with it).
     */
    #migrated(resident, context) {
        try {
            return track(this.definition.current.migrate(resident.tracker.value, resident.version, context));
        }
        catch (error) {
            const failure = asChordError(error, this.owner.label);
            this.owner.fail(failure);
            throw failure;
        }
    }
    /** A use of `resident` while unpinned: persisted, it is idle from now (Durable's granule rule). */
    #touch(resident) {
        if (this.#persistence !== undefined && !this.#sources.has(resident.key))
            this.owner.residency.touch(resident);
    }
}
/**
 * One pinned key of a keyed slot as a source (`handle.at(key)`, a keyed member's `at(key)`, `watch(key)`): the
 * document's value, `initial()` while it is absent; retirements arrive with the `retired` flag.
 */
export class KeySource extends AddressSource {
    #slot;
    key;
    /** Its pins: at 0 the slot forgets it. */
    pins = 0;
    /** Whether the key was loaded since it was pinned (always, in memory): its value is known. */
    ready;
    #initial;
    constructor(slot, key, initial, ready) {
        super(slot.owner.batch);
        this.#slot = slot;
        this.key = key;
        this.#initial = initial;
        this.ready = ready;
    }
    get value() {
        this.#slot.owner.assertLive();
        if (!this.ready) {
            const message = `${this.#slot.definition.current.name}(${this.key}): read before it was loaded`;
            throw new ChordError({ code: "not_ready", message });
        }
        return this.peek();
    }
    /** The value without the checks (inside its slot's commits). */
    peek() {
        return this.#slot.current(this.key)?.value ?? this.#initial;
    }
    /** The document was retired: `initial()` from now, with the flag. */
    retire() {
        this.retired(this.#initial);
    }
    /** A new definition took over (inside a batch): `initial()` again, the value as a root replacement. */
    retake(initial) {
        this.#initial = initial;
        if (this.ready)
            this.replaced();
    }
    /** Its slot was dropped: the watches end. */
    end() {
        this.endWatches();
    }
}
//# sourceMappingURL=keyed-slot.js.map