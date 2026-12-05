// Host data operations on a live host (decision "Documents and table rows can belong to a host"; spec
// `docs/host-keyed/spec.md` §5): the gate that serializes them and keeps activations' load phases out while one runs,
// and the coordination of one import or delete with the live objects owning data of the address: their lines held,
// what they hold of it read again inside the commit step, and adopted in one host batch after `COMMIT`.
import { awaitWithContext, withoutAbortSignal } from "../context/index.js";
import { kindOfKey } from "../contracts/internal.js";
import { invalid } from "../data/internal.js";
import { CacheRefresh } from "../store/cache-step.js";
import { deleteHostData, hostDataOwners, importHostData, readHostArchive, tableOwner, tablesToMigrate, } from "../store/host-data.js";
import { storedText } from "../store/text.js";
/**
 * The host data gate: operations (writers) one at a time in call order; activations' load phases (readers) while none
 * is exclusive. A writer becomes exclusive after its preparation (which may activate owners, as readers) and waits for
 * the load phases under way; activations arriving meanwhile wait until it ends.
 */
export class HostDataGate {
    /** The turn of the operation after the last one queued. */
    #tail = Promise.resolve();
    #readers = 0;
    /** Whether an operation is exclusive (readers wait). */
    #isExclusive = false;
    /** Readers waiting for the exclusive operation's end; the operation waiting for the readers. */
    #opened = [];
    #drained;
    /**
     * Enters an activation's load phase: at once (`undefined`, no extra turn on the common path) unless an operation is
     * exclusive; then the returned promise resolves once it ended. Every entry is paired with `leave`.
     */
    enter() {
        if (!this.#isExclusive) {
            this.#readers++;
            return undefined;
        }
        return (async () => {
            while (this.#isExclusive)
                await new Promise((resolve) => this.#opened.push(resolve));
            this.#readers++;
        })();
    }
    /** Leaves a load phase `enter` began. */
    leave() {
        if (--this.#readers === 0)
            this.#drained?.();
    }
    /**
     * Runs one operation in its turn (operations one at a time, in call order): `work` gets `exclusive`, which runs its
     * argument once the load phases under way ended, with activations kept out until it returns; between exclusive
     * sections activations load (an owner the operation activates). The waits end with `context`'s abort; the turn
     * passes on.
     */
    async turn(work, context) {
        const previous = this.#tail;
        const turn = Promise.withResolvers();
        this.#tail = previous.then(() => turn.promise);
        try {
            await awaitWithContext(previous, context);
            return await work((section) => this.#exclusive(section, context));
        }
        finally {
            // Given up while waiting for its turn: the next one waits for the earlier ones still.
            void previous.then(turn.resolve);
        }
    }
    /** Runs `section` exclusively: activations wait from now on; the load phases under way are waited for first. */
    async #exclusive(section, context) {
        this.#isExclusive = true;
        try {
            if (this.#readers > 0) {
                const drained = new Promise((resolve) => {
                    this.#drained = resolve;
                });
                await awaitWithContext(drained, context);
            }
            return await section();
        }
        finally {
            this.#isExclusive = false;
            this.#drained = undefined;
            for (const open of this.#opened.splice(0))
                open();
        }
    }
}
/**
 * Imports a host's data archive into the site's store under `options.address` or the archive's, coordinated with the
 * live owners (spec §5): read and checked; then, in the operation's turn and exclusively, against the catalog as the
 * load phases left it: the tables whose rows must migrate and their owners' histories. An owner not live for one is
 * activated (between exclusive sections) and the section runs again; with every history at hand, the commit with what
 * the owners hold of the address adopted. Owners activated for it are released when the operation ends, however.
 */
export async function importInto(site, parts, context, options) {
    const archive = await readHostArchive(parts, context);
    const target = options.address === undefined ? archive.host : storedText(options.address.key, "importHostData: address");
    const existing = options.existing ?? "refuse";
    return site.gate.turn(async (exclusive) => {
        const activated = new Map();
        try {
            for (;;) {
                const section = await exclusive(async () => {
                    const migrating = tablesToMigrate(site.store, archive);
                    const histories = historiesOf([...site.objects()], migrating);
                    const missing = migrating.filter((table) => !histories.has(table)).map(tableOwner);
                    if (missing.length > 0)
                        return { kind: "activate", owners: new Set(missing) };
                    const owners = await hostDataOwners(site.store, target, archive, context);
                    const plan = { target, existing, histories };
                    const change = (commit) => importHostData(site.store, archive, plan, commit, context);
                    return { kind: "done", counts: await coordinated(site, owners, target, context, change) };
                });
                if (section.kind === "done")
                    return section.counts;
                for (const owner of section.owners) {
                    // Activated once already, and still without a declaration of the table: it has none to migrate it.
                    const release = activated.has(owner) ? undefined : await site.activate(owner, context);
                    if (release === undefined) {
                        throw invalid("args", `importHostData: ${owner} is not served here to migrate its tables`);
                    }
                    activated.set(owner, release);
                }
            }
        }
        finally {
            for (const release of activated.values())
                release();
        }
    }, context);
}
/**
 * Deletes the data of `address` from the site's store, coordinated with the live owners (spec §5); with `only`, the
 * data of those owners (the object types of one plugin: slice 14 §6) and nothing else.
 */
export function deleteFrom(site, address, context, only) {
    const key = storedText(address.key, "deleteHostData: address");
    const run = async () => {
        const all = await hostDataOwners(site.store, key, undefined, context);
        const owners = only === undefined ? all : new Set([...all].filter((owner) => only.has(owner)));
        return coordinated(site, owners, key, context, (commit) => deleteHostData(site.store, key, commit, context, only));
    };
    return site.gate.turn((exclusive) => exclusive(run), context);
}
/** The live objects' declarations of `tables` (SQL names): the histories their rows migrate through. */
function historiesOf(objects, tables) {
    const histories = new Map();
    for (const table of tables) {
        for (const object of objects) {
            const definition = object.declaredTable(table);
            if (definition !== undefined)
                histories.set(table, definition);
        }
    }
    return histories;
}
/**
 * Runs `change` (one commit changing the data of host `key`) holding the lines of the live objects of `owners` and of
 * those with persisted documents keyed by the key's kind, taken in identity order (cancellable). Inside the commit
 * step it reads what those objects hold of the key (resident and pinned documents, live queries over tables with a
 * host column of the kind); after `COMMIT` it adopts all of it in one host batch. The commit is admitted only while
 * `context` is not aborted (`released` otherwise, nothing written). A document an object cannot
 * read fails that object after the batch.
 */
async function coordinated(site, owners, key, context, change) {
    const kind = kindOfKey(key);
    const objects = [...site.objects()]
        .filter((object) => owners.has(object.owner) || object.documents.hostSlots(kind).length > 0)
        .sort((a, b) => (a.identity < b.identity ? -1 : 1));
    const releases = [];
    try {
        for (const object of objects)
            releases.push(await acquire(object.documents, context));
        const slots = objects.flatMap((object) => object.documents
            .hostSlots(kind)
            .filter((slot) => slot.holds(key))
            .map((slot) => ({ slot, changed: { kind: "unchanged" } })));
        // Counted and adopted under the caller's telemetry; nothing after admission is cancelled by its signal.
        const quiet = withoutAbortSignal(context);
        // The reads the step ran, for the adoption: a step applied again (its group rolled back) runs the reads again, each
        // run replacing the rolled-back one as its read's tentative run, and keeps its own.
        let queries = [];
        const reads = {
            order: "write",
            apply: async (step) => {
                for (const read of slots)
                    read.changed = await read.slot.readChanged(key, step, quiet);
                // Every read over a table with a host column of the kind, joined and `exists` tables included (slice 14 §5),
                // chosen inside the step, after the writes, as a commit's refresh chooses its reads: a read opened while the
                // commit waited in the queue (a list switched to the key meanwhile) is run too.
                queries = site.store.reads.onHostKind(kind).map((read) => ({ read, run: undefined }));
                for (const each of queries) {
                    each.run = await each.read.run(step, quiet);
                    each.read.ran(step.executor, each.run);
                }
                return [];
            },
        };
        // The caches of the tables it changes read back the keys its writes named (ERNDL-1354).
        const caches = new CacheRefresh(undefined, quiet);
        const commit = {
            fence: {
                admit: () => context.abortSignal?.aborted !== true,
                adopt: () => {
                    const failed = [];
                    site.batch.commit(() => {
                        for (const { slot, changed } of slots) {
                            slot.adoptChanged(key, changed);
                            if (changed.kind === "failed")
                                failed.push([slot, changed.error]);
                        }
                        caches.adopt();
                        // Each read ran in the step before `COMMIT`.
                        for (const { read, run } of queries)
                            read.adopt(run);
                    }, quiet);
                    // Outside the batch: failing an object ends its attempt, which publishes on its own.
                    for (const [slot, error] of failed)
                        slot.owner.fail(error);
                },
            },
            after: [caches.write, reads],
        };
        try {
            return await change(commit);
        }
        catch (error) {
            // Refused or rolled back: its runs go, and the keys the index filed by them (as a commit's refresh lets go of
            // its runs, `ReadRefresh.discarded`); a run adopted already is no read's tentative run any more.
            for (const { read, run } of queries)
                if (run !== undefined)
                    read.discard(run);
            caches.discarded();
            throw error;
        }
    }
    finally {
        for (const release of releases)
            release();
    }
}
/** The line of `documents`, waited for until `context` aborts (an abandoned wait releases the line when it comes). */
async function acquire(documents, context) {
    const acquiring = documents.line.acquire();
    try {
        return await awaitWithContext(acquiring, context);
    }
    catch (error) {
        void acquiring.then((release) => release());
        throw error;
    }
}
//# sourceMappingURL=host-data.js.map