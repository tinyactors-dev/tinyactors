// Session sync over a Chord store's outbox: upload the commits after the last sequence a copy shares with a remote
// into a slot the remote creates once, pull a copy forward with `applyBatch`, restore from an archive, fold history
// into snapshots, and decide when to upload. The remote and the host's sync state are interfaces (`remote.ts`).
//
// Bounded memory: bodies are streams (`batch.ts`). An upload reads the outbox a page at a time and stops a batch at
// `BATCH_BYTES`; a pull applies a batch in chunks of at most `APPLY_BYTES`; a snapshot is exported and imported as it
// streams. Nothing holds a whole batch, snapshot or store, so a Durable Object's isolate (128 MB) can run it.
import { applyBatch } from "../store/apply-batch.js";
import { importStore } from "../store/import.js";
import { openStore } from "../store/store.js";
import { decodeBatchLines, decodeSnapshot, encodeLogLines, encodeSnapshot } from "./batch.js";
import { encodeLogLine, LogFormatError } from "./lines.js";
import { HistoryUnavailableError, LOG_START, remoteHead, remoteHistory, } from "./remote.js";
/** Commits read from the outbox per page at most. */
const OUTBOX_PAGE = 100;
/** About how much one outbox page holds: the count of the next page follows the size of the commits read. */
const PAGE_BYTES = 1024 * 1024;
/**
 * How many commits an outbox read takes before it knows their size: a turn's few small commits in one read, and at
 * most this many large ones (a long tool output, a pasted file) at once. 100 at once held about 200 MiB for a moment
 * while uploading commits of 256 KiB (`apps/p3/bench/backup.ts`).
 */
const FIRST_PAGE = 10;
/**
 * Where an upload ends a batch: once its lines (before compression) reach this size. One commit larger than this is
 * a batch of its own.
 */
export const BATCH_BYTES = 8 * 1024 * 1024;
/** How much of a batch a pull holds before it applies it: commits are applied in chunks of about this size. */
export const APPLY_BYTES = 4 * 1024 * 1024;
/** The last sequence a copy shares with the remote, counting commits an interrupted pull applied. */
function sharedHead(state, local) {
    if (state?.pulling !== undefined && local <= state.pulling)
        return local;
    return state?.syncedHead ?? LOG_START;
}
/** A store's head as a sequence: `lastSeq`, 0 for a store without commits. */
export function storeHead(store) {
    return store.lastSeq;
}
/** The store keeps no outbox, or its outbox no longer holds the commits a sync needs. */
export class OutboxUnavailableError extends Error {
    constructor(message) {
        super(message);
        this.name = "OutboxUnavailableError";
    }
}
function outboxOf(store) {
    if (store.outbox === undefined) {
        throw new OutboxUnavailableError("The session's store has no outbox: open it with { outbox: true } to sync it");
    }
    return store.outbox;
}
/** The outbox commits after `after`, a page of at most `limit`. */
export async function readOutbox(store, after, limit, context) {
    const outbox = outboxOf(store);
    if (after < outbox.floor) {
        throw new OutboxUnavailableError(`The outbox starts after ${outbox.floor}, past the synced head ${after}`);
    }
    return outbox.read(after, limit, context);
}
/**
 * Upload what this copy committed since it last shared the remote's history, from the store's outbox, and trim the
 * outbox through what the remote acknowledged. Every device continues a session as its own; whichever creates the slot
 * first continues the session, so an upload that is acknowledged stays.
 *
 * Where the outbox does not reach back to what the copy shares with the remote, the next slot is an archive slot: the
 * store's `export()` at its head. For a session the remote does not have yet, that is its first slot (the outbox was
 * turned on later, or trimmed, as for a copy backed up under a new id after it diverged); for one it has, the slot
 * after its head (the outbox was turned off, dropping commits not uploaded yet, and on again), so the history goes on
 * from a full state.
 *
 * A slot this device created already is an upload whose response was lost: the remote has the history up to its end,
 * and the upload goes on from there.
 */
export async function uploadSession(options) {
    const { sessionId, device, source, store, state, context } = options;
    const outbox = outboxOf(source);
    const saved = await state.get(sessionId, context);
    let synced = sharedHead(saved, storeHead(source));
    // The commit at the bookmark is in the outbox again only after the store lost uploaded commits (the trim through it
    // was lost too); one that differs from the one uploaded was made since, on top of a gap the remote does not know.
    if (saved?.syncedHash !== undefined && saved.syncedHead === synced) {
        const commit = await commitAt(source, synced, context);
        if (commit !== undefined && (await fingerprint(commit)) !== saved.syncedHash) {
            return { type: "behind", head: storeHead(source), syncedHead: synced };
        }
    }
    let uploaded;
    while (true) {
        // Read again on every pass: a slot this device already holds may end past what the copy still has.
        const head = storeHead(source);
        if (head < synced)
            return { type: "behind", head, syncedHead: synced };
        let to;
        let body;
        let archive = false;
        let close;
        if (outbox.floor > synced) {
            const snapshot = await exportSnapshot(source, context);
            to = snapshot.to;
            body = snapshot.body;
            close = snapshot.close;
            archive = true;
        }
        else {
            const range = await outboxRange(source, synced, context);
            if (range === undefined)
                return uploaded === undefined ? { type: "idle" } : { type: "uploaded", head: uploaded };
            to = range.to;
            body = encodeLogLines(range.lines);
        }
        const after = synced;
        let result;
        try {
            result = await store.putBatch(sessionId, after, to, device, body, context, archive ? { archive } : {});
        }
        finally {
            // A remote that answered without reading the archive leaves the export holding the commit queue.
            await close?.();
        }
        if (result.type === "refused")
            return { type: "refused", reason: result.reason };
        // A history that does not end at `after` is another one too: the remote never held this copy's past `after`.
        if (result.type === "not_head")
            return result.head === LOG_START ? { type: "remote_empty", at: after } : { type: "diverged", at: after };
        if (result.type === "exists" && result.device !== device)
            return { type: "diverged", at: after };
        synced = result.type === "created" ? to : result.to;
        const commit = await commitAt(source, synced, context);
        const syncedHash = commit === undefined ? undefined : await fingerprint(commit);
        await state.set(sessionId, { syncedHead: synced, ...(syncedHash === undefined ? {} : { syncedHash }) }, context);
        const trimmable = Math.min(synced, source.lastSeq);
        if (trimmable > outbox.floor)
            await outbox.trim(trimmable, context);
        if (result.type === "created")
            uploaded = to;
    }
}
/** The outbox's commit at `seq`, or `undefined` when the outbox no longer (or never) held it. */
async function commitAt(store, seq, context) {
    const outbox = outboxOf(store);
    if (seq <= outbox.floor || seq > store.lastSeq)
        return undefined;
    const [commit] = await outbox.read(seq - 1, 1, context);
    return commit?.seq === seq ? commit : undefined;
}
/** A commit's fingerprint: the SHA-256 of its encoded line, hex. Web Crypto: it runs in Node and in Workers alike. */
async function fingerprint(commit) {
    const digest = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(encodeLogLine(commit)));
    return Array.from(new Uint8Array(digest), (byte) => byte.toString(16).padStart(2, "0")).join("");
}
/**
 * The next batch after `after`: where it ends and its lines, the outbox read a page at a time until the lines reach
 * `BATCH_BYTES` (one commit at least). Undefined when the outbox has nothing after `after`. The lines are kept, at most
 * a batch of them, so the body is the same read: reading the range again for the body held each batch twice.
 */
async function outboxRange(store, after, context) {
    let to;
    let bytes = 0;
    const lines = [];
    const pages = new OutboxPages(store, after, context);
    scan: for (let page = await pages.next(); page.length > 0; page = await pages.next()) {
        for (const { commit, line } of page) {
            if (to !== undefined && bytes + line.length > BATCH_BYTES)
                break scan;
            bytes += line.length;
            lines.push(line);
            to = commit.seq;
        }
        if (bytes >= BATCH_BYTES)
            break;
    }
    return to === undefined ? undefined : { to, lines };
}
/**
 * Pages of the outbox after a sequence, each about `PAGE_BYTES`, each commit with its line: the outbox reads by count,
 * so the next page's count follows the lines read so far (`FIRST_PAGE` to start, up to `OUTBOX_PAGE`, one commit at
 * least). A run of large commits reads one at a time instead of `OUTBOX_PAGE` of them at once.
 */
class OutboxPages {
    #store;
    #context;
    #after;
    #limit = FIRST_PAGE;
    #done = false;
    constructor(store, after, context) {
        this.#store = store;
        this.#after = after;
        this.#context = context;
    }
    async next() {
        if (this.#done)
            return [];
        const commits = await readOutbox(this.#store, this.#after, this.#limit, this.#context);
        if (commits.length < this.#limit)
            this.#done = true;
        if (commits.length === 0)
            return [];
        this.#after = commits.at(-1).seq;
        const page = commits.map((commit) => ({ commit, line: encodeLogLine(commit) }));
        const average = page.reduce((size, { line }) => size + line.length, 0) / page.length;
        this.#limit = Math.max(1, Math.min(OUTBOX_PAGE, Math.floor(PAGE_BYTES / average)));
        return page;
    }
}
/**
 * The store's state as a streamed snapshot body. The export holds the store's commit queue from its first part until
 * the body is read to the end or `close()` is called, so `to` (its manifest's `lastSeq`) is exactly what it holds.
 */
async function exportSnapshot(store, context) {
    const parts = store.export(context);
    const first = await parts.next();
    if (first.done || first.value.kind !== "manifest") {
        await parts.return?.(undefined);
        throw new Error("A store export does not start with its manifest");
    }
    const manifest = first.value;
    return {
        to: manifest.lastSeq,
        body: encodeSnapshot((async function* () {
            yield manifest;
            yield* parts;
        })()),
        close: async () => {
            await parts.return?.(undefined);
        },
    };
}
/**
 * Apply a batch body to `store` as it streams, in chunks of about `APPLY_BYTES`, skipping the commits the store has
 * (a pull resuming inside a batch). Each chunk is one `applyBatch()` transaction; a pull stopped between chunks
 * resumes after the last applied one. The body must end exactly at its slot's end `to`: a commit past it, or a body
 * that stops before it, is a body that does not match its slot (`LogFormatError`), and the copy would otherwise claim
 * history the remote's slots do not have.
 */
async function applyBody(store, body, to, context) {
    let chunk = [];
    let bytes = 0;
    for await (const line of decodeBatchLines(body)) {
        if (line.commit.seq > to)
            throw new LogFormatError(`A batch ending at ${to} holds commit ${line.commit.seq}`);
        if (line.commit.seq <= store.lastSeq)
            continue;
        chunk.push(line.commit);
        bytes += line.bytes;
        if (bytes >= APPLY_BYTES) {
            await applyBatch(store, chunk, context);
            chunk = [];
            bytes = 0;
        }
    }
    if (chunk.length > 0)
        await applyBatch(store, chunk, context);
    if (store.lastSeq !== to)
        throw new LogFormatError(`A batch ending at ${to} stops at ${store.lastSeq}`);
}
/** This copy has commits it has not uploaded: upload them first, which may find that the copy diverged. */
export class UnsyncedCommitsError extends Error {
    constructor(sessionId, localHead, syncedHead) {
        super(`This copy of session ${sessionId} is at ${localHead}, past what it shares with the remote (${syncedHead})`);
        this.name = "UnsyncedCommitsError";
    }
}
/**
 * Apply what the remote has after the local head; into an empty backend, that restores the session (from the newest
 * archive along its history, if any) and opens its store with an outbox. Resolves with the store, which the caller
 * owns and closes. Nothing may hold the store's claims (no `StoreStorage`, no Harness): `applyBatch()` refuses then.
 *
 * A copy with commits it has not uploaded rejects with `UnsyncedCommitsError` instead of getting the remote's commits
 * spliced onto its own. A copy whose history folding removed, or that an archive slot continues (a full state, which
 * does not apply on top of a store), rejects with `HistoryUnavailableError` and restores into a fresh backend.
 */
export async function pullSession(options) {
    const { sessionId, store: remote, local, state, context } = options;
    const listing = await remote.list(sessionId, context);
    let target = local.kind === "store" ? local.store : undefined;
    const at = () => (target === undefined ? LOG_START : storeHead(target));
    // A store copy is its own target from the start: only an empty backend has none yet, opened when first needed.
    const targetStore = async () => {
        target ??= await openStore(local.backend, context, { outbox: true });
        return target;
    };
    const synced = sharedHead(await state.get(sessionId, context), at());
    if (at() > synced)
        throw new UnsyncedCommitsError(sessionId, at(), synced);
    const history = remoteHistory(listing, at());
    let marked = false;
    try {
        const bodies = [];
        if (history.snapshot !== undefined) {
            const snapshot = history.snapshot;
            bodies.push({ to: snapshot, archive: true, read: () => remote.getSnapshot(sessionId, snapshot, context) });
        }
        for (const batch of history.batches) {
            bodies.push({
                to: batch.to,
                archive: batch.archive === true,
                read: () => remote.getBatch(sessionId, batch.after, context),
            });
        }
        for (const body of bodies) {
            if (body.to <= at())
                continue;
            const opened = await body.read();
            if (opened === undefined)
                throw new HistoryUnavailableError(at());
            await readBody(opened, async (bytes) => {
                marked = true;
                await state.set(sessionId, { syncedHead: at(), pulling: body.to }, context);
                if (body.archive) {
                    // An archive restores a whole store: only into an empty backend.
                    if (target !== undefined || local.kind !== "empty")
                        throw new HistoryUnavailableError(at());
                    target = await importStore(local.backend, decodeSnapshot(bytes), context, { outbox: true });
                    if (target.lastSeq !== body.to) {
                        throw new LogFormatError(`A store archive ending at ${body.to} holds ${target.lastSeq}`);
                    }
                }
                else {
                    // Every `Store` is a `ChordStore` (its public face), and applying a batch takes the store's own steps.
                    await applyBody((await targetStore()), bytes, body.to, context);
                }
            });
            await state.set(sessionId, { syncedHead: at() }, context);
        }
        const store = await targetStore();
        const head = at();
        if (head < remoteHead(listing))
            throw new HistoryUnavailableError(head);
        await state.set(sessionId, { syncedHead: head }, context);
        // What the remote holds needs no upload: the outbox keeps only this copy's own commits.
        const outbox = store.outbox;
        if (outbox !== undefined && head > outbox.floor)
            await outbox.trim(head, context);
        return { store, head };
    }
    catch (error) {
        // `pulling` covers a pull a crash stopped; one that failed while this process runs ends here. What the copy has
        // now is the remote's, and a commit of its own after this must not count as the remote's (it would never be
        // uploaded). The original error is the one to report, also when this write fails.
        if (marked)
            await state.set(sessionId, { syncedHead: at() }, context).catch(() => { });
        // A store this pull opened is the caller's only on success.
        if (local.kind === "empty" && target !== undefined)
            await target.close(context).catch(() => { });
        throw error;
    }
}
/**
 * Run `read` over a remote's body, then release the body: also when `read` stopped early or never started it. A body
 * may hold a file or a connection until its iterator's `return()`, which `for await` calls only once it started.
 */
async function readBody(body, read) {
    const iterator = body[Symbol.asyncIterator]();
    try {
        await read({ [Symbol.asyncIterator]: () => iterator });
    }
    finally {
        await iterator.return?.();
    }
}
/**
 * Fold a session's history into one snapshot: restore it into `scratch` (an empty backend; a file or a Durable Object's
 * SQLite storage, not `:memory:`, so the restored store is not held in memory), upload its `export()` as a snapshot, drop the commits of the batches it covers, keeping their
 * slots taken, and delete older snapshots. The remote runs this, not clients.
 */
export async function foldSession(options) {
    const { sessionId, store, scratch, context } = options;
    const listing = await store.list(sessionId, context);
    const history = remoteHistory(listing);
    if (history.batches.length + (history.snapshot === undefined ? 0 : 1) < 2)
        return undefined;
    const restored = await pullSession({
        sessionId,
        store,
        local: { kind: "empty", backend: scratch },
        state: new ScratchState(),
        context,
    });
    try {
        const snapshot = await exportSnapshot(restored.store, context);
        try {
            await store.putSnapshot(sessionId, snapshot.to, snapshot.body, context);
        }
        finally {
            await snapshot.close();
        }
        await store.foldBatches(sessionId, 
        // Every slot the snapshot covers, also those before an archive slot the restore started from.
        listing.batches
            .filter((batch) => batch.to <= snapshot.to && batch.folded !== true)
            .map((batch) => batch.after), context);
        await store.deleteSnapshots(sessionId, listing.snapshots.filter((at) => at < snapshot.to), context);
        return snapshot.to;
    }
    finally {
        await restored.store.close(context);
    }
}
/** Sync state for a restore nobody continues. */
class ScratchState {
    #state;
    async get() {
        return this.#state;
    }
    async set(_sessionId, state) {
        this.#state = state;
    }
    async delete() {
        this.#state = undefined;
    }
}
/**
 * Decides when to flush: some time after a commit, sooner after an urgent one, one flush at a time. Commits that arrive
 * during a flush keep their urgency and schedule the next one when it ends. A failed flush is retried with backoff
 * until one succeeds, so the last commits of a turn do not wait for the next commit; until then no commit schedules a
 * flush before the retry.
 */
export class FlushScheduler {
    #options;
    #due;
    #disarm;
    #running;
    /** When the commits that arrived during a flush want the next one. */
    #pendingDue;
    #failures = 0;
    /** After a failed flush, the retry's time: no flush is armed before it. Once the retry ran it lies in the past. */
    #notBefore;
    #closed = false;
    constructor(options) {
        this.#options = options;
    }
    /** A commit landed. */
    notify(urgent) {
        if (this.#closed)
            return;
        const due = this.#options.now() + (urgent ? (this.#options.urgentMs ?? 200) : (this.#options.intervalMs ?? 5000));
        if (this.#running !== undefined) {
            this.#pendingDue = Math.min(this.#pendingDue ?? due, due);
            return;
        }
        this.#arm(due);
    }
    /** Flush now, after a flush underway, and stop scheduling. A failure rejects. */
    async close() {
        this.#closed = true;
        this.#disarm?.();
        this.#disarm = undefined;
        this.#due = undefined;
        await this.#running;
        await this.#options.flush();
    }
    #arm(wanted) {
        // A commit during a backoff waits for the retry: else a busy session retried a down remote every urgent delay.
        const due = Math.max(wanted, this.#notBefore ?? wanted);
        if (this.#due !== undefined && this.#due <= due)
            return;
        this.#disarm?.();
        this.#due = due;
        this.#disarm = this.#options.setTimer(() => void this.#run(), Math.max(0, due - this.#options.now()));
    }
    #run() {
        this.#disarm = undefined;
        this.#due = undefined;
        this.#running = (async () => {
            let retry;
            try {
                await this.#options.flush();
                this.#failures = 0;
            }
            catch (error) {
                this.#options.onError(error);
                const delay = (this.#options.retryMs ?? 1000) * 2 ** this.#failures;
                this.#failures++;
                retry = this.#options.now() + Math.min(delay, this.#options.maxRetryMs ?? 60_000);
                this.#notBefore = retry;
            }
            finally {
                this.#running = undefined;
            }
            if (this.#closed)
                return;
            const pending = this.#pendingDue;
            this.#pendingDue = undefined;
            // A retry waits for its backoff even when commits arrived: they flush with it.
            const due = retry ?? pending;
            if (due !== undefined)
                this.#arm(due);
        })();
        return this.#running;
    }
}
//# sourceMappingURL=client.js.map