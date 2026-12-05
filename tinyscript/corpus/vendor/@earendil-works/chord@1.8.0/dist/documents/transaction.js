// Transactions (§9, R12, R13): drafts of an object's documents, prepared and adopted in one batch, with Chord's own
// staged changes (job runs, §15), fenced by the token they run under; they run on the object's line (`line.ts`).
import { withoutAbortSignal } from "../context/index.js";
import { ChordError } from "../data/index.js";
import { asChordError } from "../data/internal.js";
import { track } from "../delta/index.js";
import { stageCheck } from "../store/cache-check.js";
import { CacheRefresh } from "../store/cache-step.js";
import { ReadRefresh } from "../store/reads.js";
import { refusalOf } from "../store/refusal.js";
import { TableChanges } from "../store/table-changes.js";
import { pagedRows, TableHandle } from "../store/table-handle.js";
import { checkReadable } from "./persistence.js";
const IMMEDIATE = { kind: "immediate" };
/**
 * One transaction of an object, under the seal token of whoever runs it (an attempt, a job run's invocation, the
 * object). Commit prepares every draft (Delta records ops and checks only placed values) and adopts the changed
 * documents and the staged changes in one batch; drafts are revoked once it settles. Cut at its token's seal, it
 * discards everything, releases the line and refuses every later use.
 */
export class Transaction {
    #documents;
    token;
    #release;
    #context;
    #entries = new Map();
    /** Chord's own staged changes, by their owner (a job); made by the first. */
    #staged;
    /**
     * The store writes, in staging order, and the store they commit to; made by the first (the flag that sends the
     * commit through the store's step, W12).
     */
    #writes;
    /** The tables written, each with its writes and overlay. */
    #tables;
    /** `tx.*` reads underway: a callback settling with one is refused (rule 3, as Durable's). */
    #pending = 0;
    /** When its commit reaches the store (a run state's deferred change, D8). */
    #persistence;
    #state = "open";
    /** The error its cut throws, once cut (one instance: `cutWith` tells it from other failures). */
    #cut;
    /** Rejected by `cut` while the commit waits in the store's queue: its caller is told at once (rule 3). */
    #queued;
    /** What its commit adopts, once it started (telemetry's `chord.commit` counts it when asked). */
    #adoptions = [];
    /** The table rows its commit's step changed, once it committed through the store. */
    #rows = 0;
    /** The error a step check refused its commit with last: the commit rejects with it unchanged. */
    #refusal;
    constructor(documents, token, release, context, persistence = IMMEDIATE) {
        this.#documents = documents;
        this.token = token;
        this.#release = release;
        this.#context = context;
        this.#persistence = persistence;
    }
    /**
     * The store writes of this transaction, which `write`s join (Chord's own documents: a job's run records): made by the
     * first, which sends the commit through `store`'s step.
     */
    stageStore(store) {
        this.#writes ??= { store, staged: [] };
        return this.#writes.staged;
    }
    /**
     * What its commit adopted: its documents, their ops, its store writes and the table rows they changed (all 0 before
     * it committed).
     */
    committed() {
        let ops = 0;
        for (const { prepared } of this.#adoptions)
            ops += prepared?.ops.length ?? 0;
        return { documents: this.#adoptions.length, ops, writes: this.#writes?.staged.length ?? 0, rows: this.#rows };
    }
    /** The object whose transaction this is. */
    get documents() {
        return this.#documents;
    }
    draft(handle, key = "") {
        // Not `async`: the draft's promise is returned as it is, without another promise around it (the in-memory path
        // stays as cheap as before the store); a throw still reaches the caller as a rejection.
        let slot;
        let at;
        // Keyed keys are the handle's (`keyOf`: an address's key for a host-keyed one, an empty string refused there)
        // and follow the text rules (`KeyedSlot.key`); a singleton's key is always "".
        try {
            slot = this.#slotOf(handle);
            at = slot.key(slot.keyOf(key));
        }
        catch (error) {
            return Promise.reject(error);
        }
        // The entry is made for this handle's slot, whose documents are `T`.
        return this.draftSlot(slot, at);
    }
    /**
     * The draft of the document at `key` of `slot` (Chord's own slots, a job's run states). A cold persisted document
     * is loaded first, inside the transaction (it holds the line); the draft counts as pending until it settles (rule
     * 3). A warm draft settles at once.
     */
    async draftSlot(slot, key) {
        const entry = this.#entry(slot, key);
        const persisted = slot.persisted;
        if (entry.draft !== undefined || entry.retire || persisted?.cold(key) !== true)
            return this.#begin(entry);
        this.#pending++;
        try {
            await persisted.load(key, this.#context, this.token);
            this.#assertOpen();
            return this.#begin(entry);
        }
        finally {
            this.#pending--;
        }
    }
    async retire(handle, key = "") {
        const slot = this.#slotOf(handle);
        const at = slot.key(slot.keyOf(key));
        const entry = this.retireSlot(slot, at);
        const persisted = slot.persisted;
        // A cold persisted document is found, not loaded (one read; absent: a no-op, R13); a version or fingerprint
        // the code cannot read fails the owner as a load would (R15): a retirement of it is no exception.
        if (entry.found === undefined && persisted?.cold(at)) {
            const found = await this.#track(persisted.persistence.find(at, this.#context));
            // Cut meanwhile: its attempt was sealed, and failing the owner now would fail its successor.
            this.#assertOpen();
            if (found !== undefined)
                checkFound(found, persisted, slot);
            entry.found = found?.stored;
        }
    }
    /** Retires the document at `key` of `slot` when the transaction commits. */
    retireSlot(slot, key) {
        const entry = this.#entry(slot, key);
        entry.draft?.change.abort();
        entry.draft = undefined;
        entry.retire = true;
        return entry;
    }
    start(job, args, options = {}) {
        // Job handles are Chord's own: `self.job` made them.
        return job.stage(this, args, this.#context, options);
    }
    get(table, key) {
        const handle = this.#handle(table);
        const changes = this.#tables?.get(handle);
        const read = changes === undefined ? handle.get(key, this.#context) : changes.get(key, this.#context);
        // The handle's rows are the table's, typed by `C`.
        return this.#track(read);
    }
    page(table, q, limit, options = {}) {
        // As in `get`; the query's table is checked against the handle's.
        const read = this.#handle(table).page(q, limit, this.#context, options);
        return this.#track(read);
    }
    rows(table, q) {
        // Each page through `page`: checked against the handle and tracked as a pending read.
        return pagedRows(q, (limit, options) => this.page(table, q, limit, options));
    }
    put(table, row) {
        this.#changes(table).put(row);
    }
    update(table, key, set) {
        this.#changes(table).update(key, set);
    }
    delete(table, key) {
        this.#changes(table).delete(key);
    }
    updateWhere(table, where, set) {
        this.#changes(table).updateWhere(where, set);
    }
    deleteWhere(table, where) {
        this.#changes(table).deleteWhere(where);
    }
    check(check) {
        this.#assertOpen();
        const store = this.#documents.store;
        if (store === undefined)
            throw new Error(`${this.#documents.label}: tx.check needs the host's store`);
        this.stageStore(store).push(stageCheck(check, (error) => {
            this.#refusal = error;
        }));
    }
    /** The changes `owner` staged in this transaction, made by `make` on its first use. */
    stage(owner, make) {
        this.#assertOpen();
        this.#staged ??= new Map();
        let staged = this.#staged.get(owner);
        if (staged === undefined) {
            staged = make();
            this.#staged.set(owner, staged);
        }
        // Each owner stages one kind of change, the one its `make` returns.
        return staged;
    }
    /** The changes `owner` staged in this transaction so far, if any. */
    staged(owner) {
        // As in `stage`: the owner's own kind.
        return this.#staged?.get(owner);
    }
    /**
     * Prepares every draft and adopts what changed, and the staged changes, in one batch; nothing when nothing changed.
     * A document retired and drafted anew is removed, then adopted: its frame carries the retirement. Persisted
     * documents stage their writes here (rule 8), which sends the commit through the store's step.
     */
    commit() {
        this.#assertOpen();
        if (this.#pending > 0)
            throw new Error(`${this.#documents.label}: the callback settled before its pending tx operations`);
        if (this.#tables !== undefined) {
            this.#refreshCaches(this.#tables);
            this.#refreshQueries(this.#tables);
        }
        this.#state = "committing";
        this.#context.abortSignal?.throwIfAborted();
        const adoptions = [];
        for (const entries of this.#entries.values()) {
            for (const entry of entries.values()) {
                let prepared = entry.draft?.change.prepare();
                if (prepared !== undefined && prepared.ops.length === 0) {
                    prepared.abort();
                    prepared = undefined;
                }
                const { slot, key } = entry;
                const retires = entry.retire && (slot.current(key) !== undefined || entry.found !== undefined);
                if (prepared === undefined && !retires)
                    continue;
                const persisted = slot.persisted;
                let stored;
                if (persisted !== undefined) {
                    const writes = this.stageStore(persisted.persistence.store);
                    const was = persisted.stored(key) ?? entry.found;
                    stored = persisted.stage(key, { prepared, retires }, was, writes, this.#persistence);
                }
                adoptions.push({ entry, prepared, retires, stored });
            }
        }
        const writes = this.#writes;
        this.#adoptions = adoptions;
        if (writes === undefined) {
            this.#adopt(adoptions);
            this.#state = "committed";
            return;
        }
        return this.#step(writes.store, writes.staged, adoptions);
    }
    /**
     * Commits through the store's step (§3): admitted while neither cut nor sealed (else `released`, nothing written),
     * then the documents and staged changes adopted inside the step. Once queued, the caller's abort no longer counts;
     * a cut while queued rejects `released` at once (the queue drops the entry at its admission, writing nothing).
     */
    async #step(store, staged, adoptions) {
        const fence = {
            admit: () => {
                if (this.#state !== "committing" || this.token.sealed)
                    return false;
                this.#state = "stepping";
                return true;
            },
            adopt: (_seq, _ids, rows) => {
                this.#rows = rows;
                this.#adopt(adoptions);
            },
        };
        this.#queued = Promise.withResolvers();
        try {
            // The race handles the commit's own later rejection too.
            await Promise.race([store.commit(staged, fence, withoutAbortSignal(this.#context)), this.#queued.promise]);
        }
        catch (error) {
            if (this.#state === "cut")
                throw this.#cutError();
            // A step check's refusal is the plugin's own decision: the commit rejects with it, the object stays live.
            if (error === this.#refusal)
                throw error;
            throw this.#refused(error);
        }
        finally {
            this.#queued = undefined;
        }
        this.#state = "committed";
    }
    /**
     * The error a commit the store rejected rejects with (D4): the store's own (`released`, `storage_failed`) as it
     * is; a refused step classified, an `int` `CHECK` failing only this transaction (`invalid/args`), any other refusal
     * failing the live object `broken` too (memory and disk disagree).
     */
    #refused(error) {
        const refusal = refusalOf(error, this.#documents.label);
        if (refusal === undefined)
            return error;
        if (refusal.kind === "broken")
            this.#documents.fail(refusal.error);
        return refusal.error;
    }
    /**
     * Adopts the changed documents (persisted ones with what the commit stored of them) and the staged changes in one
     * batch; nothing when nothing changed.
     */
    #adopt(adoptions) {
        const staged = this.#staged;
        if (adoptions.length === 0 && staged === undefined)
            return;
        this.#documents.batch.commit(() => {
            for (const { entry, prepared, retires, stored } of adoptions) {
                if (retires)
                    entry.slot.retire(entry.key);
                if (prepared === undefined)
                    continue;
                entry.slot.adopt(entry.key, entry.draft.tracker, prepared, stored);
            }
            for (const each of staged?.values() ?? [])
                each.adopt();
        }, this.#context);
    }
    /** Aborts every draft and prepared change. */
    discard() {
        if (this.#state === "cut")
            return;
        this.#state = "discarded";
        this.#abortDrafts();
    }
    /**
     * Its token was sealed while it held the line: every draft is aborted, the line released, and every later use,
     * its commit included, throws `released`.
     */
    cut() {
        // A commit admitted to the step runs to its end; one still queued is refused at admission.
        if (this.#state !== "open" && this.#state !== "committing")
            return;
        this.#state = "cut";
        this.#abortDrafts();
        this.#release();
        this.#queued?.reject(this.#cutError());
    }
    /** Tells the staged changes how the transaction ended; runs once the object's line is free. */
    settle() {
        if (this.#staged === undefined)
            return;
        const committed = this.#state === "committed";
        for (const staged of this.#staged.values()) {
            if (committed)
                staged.committed();
            else
                staged.discarded();
        }
    }
    #abortDrafts() {
        for (const entries of this.#entries.values())
            for (const entry of entries.values())
                entry.draft?.change.abort();
    }
    /** The slot behind a handle of this object, after the handle's version fence (R15). */
    #slotOf(handle) {
        // Handles are Chord's own: `self.document` made them.
        const { slot, version } = handle;
        slot.definition.assertVersion(version);
        return slot;
    }
    #entry(slot, key) {
        this.#assertOpen();
        if (slot.owner !== this.#documents) {
            throw new Error(`${this.#documents.label}: a transaction drafts only its own object's documents`);
        }
        let entries = this.#entries.get(slot);
        if (entries === undefined) {
            entries = new Map();
            this.#entries.set(slot, entries);
        }
        let entry = entries.get(key);
        if (entry === undefined) {
            entry = { slot, key, draft: undefined, retire: false, found: undefined };
            entries.set(key, entry);
        }
        return entry;
    }
    #assertOpen() {
        if (this.#state === "open")
            return;
        if (this.#state === "cut")
            throw this.#cutError();
        throw new Error(`${this.#documents.label}: the transaction has settled`);
    }
    /** The one error every use after its cut throws, made by the first. */
    #cutError() {
        this.#cut ??= new ChordError({
            code: "released",
            reason: "discarded",
            message: `${this.#documents.label}: the transaction was discarded at the seal`,
        });
        return this.#cut;
    }
    /** Whether `error` is its cut's: the seal discarded it, nothing else failed it. */
    cutWith(error) {
        return this.#cut !== undefined && error === this.#cut;
    }
    /** The handle behind `table`, one of this object's tables (another object's is refused). */
    #handle(table) {
        this.#assertOpen();
        // Plugin code may pass any table: only this object's handles are taken.
        const handle = table;
        if (!(handle instanceof TableHandle) || handle.owner.scope !== this.#documents) {
            throw new Error(`${this.#documents.label}: a transaction writes only its own object's tables`);
        }
        handle.assertVersion();
        return handle;
    }
    /** The writes to `table` in this transaction, made by the first. */
    #changes(table) {
        const handle = this.#handle(table);
        this.#tables ??= new Map();
        let changes = this.#tables.get(handle);
        if (changes === undefined) {
            this.#writes ??= { store: handle.store, staged: [] };
            changes = new TableChanges(handle, this.#writes.staged);
            this.#tables.set(handle, changes);
        }
        return changes;
    }
    /**
     * Stages the refresh of the store's reads over the tables this transaction wrote (slice 14 §3.2): the reads are
     * chosen and tested in the commit step, after every table write staged so far (the callback's), and published in
     * the commit's batch. Staged whether or not a read exists now: one opened while this commit waits is refreshed too.
     */
    #refreshQueries(tables) {
        const written = [...tables.keys()].map((handle) => handle.sql.table);
        const changes = () => [...tables.values()].flatMap((each) => each.changes());
        const refresh = new ReadRefresh(this.#writes.store.reads, written, changes, this.#context);
        this.#writes.staged.push(refresh.write);
        this.stage(refresh, () => refresh);
    }
    /**
     * Stages the caches' part of this commit (ERNDL-1354) when a cache keeps a written table current: in the step, after
     * the table writes staged so far, the keys they changed are read back; adopted with the commit's batch. A table's
     * cache is its owner's, loaded before the owner went live, so it exists already when the owner writes.
     */
    #refreshCaches(tables) {
        if (!this.#writesCached(tables.keys()))
            return;
        const refresh = new CacheRefresh([...tables.values()], this.#context);
        this.#writes.staged.push(refresh.write);
        this.stage(refresh, () => refresh);
    }
    /** Whether a cache keeps one of the tables of `handles` current. */
    #writesCached(handles) {
        const { caches } = this.#writes.store;
        for (const handle of handles)
            if (caches.get(handle.sql.table) !== undefined)
                return true;
        return false;
    }
    /** Counts `read` as pending until the operation's promise settles (rule 3). */
    async #track(read) {
        this.#pending++;
        try {
            return await read;
        }
        finally {
            this.#pending--;
        }
    }
    /** The entry's draft, begun on the current document (or a fresh `initial()`) by the first use. */
    #begin(entry) {
        if (entry.draft === undefined) {
            const { slot, key } = entry;
            const current = entry.retire ? undefined : slot.current(key);
            const tracker = current ?? track(slot.initial(this.#context));
            entry.draft = { tracker, change: tracker.beginChange() };
        }
        return entry.draft.change.state;
    }
}
/** Throws, failing `slot`'s owner `broken`, when its definition cannot read the cold document `found` (R15). */
function checkFound(found, persisted, slot) {
    try {
        const definition = persisted.definition.current;
        persisted.persistence.checkHost(found.host, definition);
        checkReadable({ version: found.stored.version, fingerprint: found.fingerprint }, definition);
    }
    catch (error) {
        const failure = asChordError(error, slot.owner.label);
        slot.owner.fail(failure);
        throw failure;
    }
}
//# sourceMappingURL=transaction.js.map