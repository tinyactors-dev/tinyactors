// Persisted documents' store side (slice 6a §8, §10): a slot's address in the documents engine, what is stored of each
// loaded document (Durable's `LoadedDocument` fields), its loads with the version and fingerprint checks and the
// checked `migrate`, and the writes one commit stages for a changed or retired document.
import { kindOfKey } from "../contracts/internal.js";
import { changeDocument, createDocument, findDocument, listDocumentKeys, loadDocument, retireDocument, } from "../store/engine.js";
import { chordMetrics } from "../telemetry.js";
/**
 * The documents of one persisted name on one object: `(<object type>, namespace, name, key)`, the namespace `chord` for
 * `self.document`, `chord.jobs` and `chord.job-states` for persisted job runs (slice 6b D5).
 */
export class Persistence {
    store;
    #address;
    /** The host kind whose addresses key the documents: their records belong to the host (`host` = the key). */
    #host;
    /**
     * `owner` is the object's type (R2); `kind` the definition's or the job's name; `host` the host kind of a
     * host-keyed definition.
     */
    constructor(store, owner, namespace, kind, host) {
        this.store = store;
        this.#address = { owner, namespace, kind };
        this.#host = host;
    }
    /**
     * The stored document at `key`, `undefined` when absent: found and loaded with plain reads (a store error rejects
     * as the store's). Counted (`chord.store.loads`).
     */
    async read(key, context) {
        const address = this.at(key);
        const document = await this.store.read(async (executor) => {
            const record = await findDocument(executor, address);
            return record === undefined ? undefined : loadDocument(executor, record);
        }, context);
        if (document !== undefined)
            chordMetrics(context.telemetry.metrics).counter("chord.store.loads").add(1);
        return document;
    }
    /**
     * `document` as `definition` reads it: a stored version newer than the code's, or the same version with another
     * fingerprint (D9), or a record whose host does not match the keys (`checkHost`), throws; an older one is migrated
     * and the result checked once (R8). What throws here is the code's (a failing `migrate` too, whatever it throws),
     * never the store's.
     */
    decode(document, definition, context) {
        const { record, deltasSinceBase } = document;
        this.checkHost(record.host, definition);
        checkReadable(record, definition);
        // The engine stores what commits gave it: JSON objects of the record's version.
        const stored = document.value;
        const value = record.version === definition.version ? stored : definition.migrate(stored, record.version, context);
        return {
            value,
            stored: { id: record.id, revision: record.revision, version: record.version, deltasSinceBase },
        };
    }
    /**
     * What is stored of the live document at `key` without loading it (a retirement's find) and the schema fingerprint
     * it was stored with (`checkReadable` takes both), `undefined` when absent.
     */
    async find(key, context) {
        const record = await this.store.read((executor) => findDocument(executor, this.at(key)), context);
        if (record === undefined)
            return undefined;
        // The change counter is all a retirement needs; `deltasSinceBase` is not read for one.
        const stored = { id: record.id, revision: record.revision, version: record.version, deltasSinceBase: 0 };
        return { stored, fingerprint: record.fingerprint, host: record.host };
    }
    /**
     * Throws unless a record's `host` fits how `definition` keys its documents: a host-keyed definition reads only
     * records belonging to their key's host (`host` set: the key is the address key), a string-keyed one or a singleton
     * only records belonging to none. No implicit conversion: the owner fails, the data stays (an explicit store
     * migration converts it).
     */
    checkHost(host, definition) {
        const keyedBy = this.#host;
        if (keyedBy === undefined && host === undefined)
            return;
        if (keyedBy !== undefined && host !== undefined)
            return;
        const stored = host === undefined ? "string keys" : `addresses of ${kindOfKey(host)}`;
        const declared = keyedBy === undefined ? "string keys" : `addresses of ${keyedBy.kind}`;
        throw new Error(`${definition.name}: stored with ${stored}, declared with ${declared} (convert it explicitly)`);
    }
    /** Up to `limit` keys of live documents after `after`, in code point order. */
    keys(after, limit, context) {
        return this.store.read((executor) => listDocumentKeys(executor, this.#address, after, limit), context);
    }
    /**
     * Stages one commit's writes of the document at `key` into `writes` (rule 8: serialized here, before the queue):
     * its retirement when `retired` is stored, then its creation, or the change of `stored` (a base when created, when
     * the stored version is older, or when `checkpointWhen` asks; a delta otherwise), `held` ops stored before the
     * change's own (D8: a held base makes it a base). Returns what the commit stores.
     */
    stage(key, definition, stored, change, writes, held) {
        const { prepared, retires } = change;
        if (retires && stored !== undefined)
            writes.push(retireDocument(stored.id, stored.revision));
        if (prepared === undefined)
            return { kind: "retire" };
        const { version, fingerprint } = definition;
        if (retires || stored === undefined) {
            const base = { version, fingerprint, value: prepared.value };
            const created = { id: 0 };
            // A host-keyed document's key is its host's address key: its record belongs to that host.
            const address = this.#host === undefined ? this.at(key) : { ...this.at(key), host: key };
            const write = createDocument(address, base, JSON.stringify(prepared.value), (id) => {
                created.id = id;
            });
            writes.push(write);
            return { kind: "create", version, created };
        }
        const info = { deltasSinceBase: stored.deltasSinceBase };
        const base = held?.base === true ||
            stored.version !== version ||
            definition.checkpointWhen(prepared.value, prepared.ops, info);
        const ops = held === undefined ? prepared.ops : [...held.ops, ...prepared.ops];
        const content = base
            ? { kind: "base", version, fingerprint, value: prepared.value }
            : { kind: "delta", version, ops };
        const text = JSON.stringify(base ? prepared.value : ops);
        writes.push(changeDocument(stored.id, stored.revision, content, text));
        const deltasSinceBase = base ? 0 : stored.deltasSinceBase + 1;
        return { kind: "change", stored: { id: stored.id, revision: stored.revision + 1, version, deltasSinceBase } };
    }
    /** The address of `key`: a singleton's (`""`) has no key. */
    at(key) {
        return key === "" ? this.#address : { ...this.#address, key };
    }
}
/**
 * Throws when `definition` cannot read a document stored at `stored`'s version and fingerprint: a newer version than
 * the code's, or the same version with another fingerprint (D9). A load and a retirement check alike (R15).
 */
export function checkReadable(stored, definition) {
    const { name, version, fingerprint } = definition;
    if (stored.version > version) {
        throw new Error(`${name}: stored at version ${stored.version}, newer than the code's ${version}`);
    }
    if (stored.version === version && stored.fingerprint !== fingerprint) {
        throw new Error(`${name}: stored with another schema at version ${version} (a schema changed without a bump)`);
    }
}
/** What is stored after a commit's `change` was adopted. */
export function storedAfter(change) {
    switch (change.kind) {
        case "retire":
            return undefined;
        case "create":
            return { id: change.created.id, revision: 1, version: change.version, deltasSinceBase: 0 };
        case "change":
        case "held":
            return change.stored;
    }
}
//# sourceMappingURL=persistence.js.map