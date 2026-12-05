// A persisted job's run records in its object's store (slice 6b §4.1, D5): the record document of each unsettled run
// (namespace `chord.jobs`, kind the job name, key the run id, `history: none`), written whole in the transactions that
// change the run, and read once per object when it first activates; for a run of another job version, also what is
// stored of its state document (`chord.job-states`), never decoded, so its drop retires it whatever the code declares.
import { changeDocument, createDocument, retireDocument } from "../store/engine.js";
import { RUN_RECORD, recordOf } from "./stored.js";
/** The keys a load reads per page. */
const KEYS_PAGE = 100;
/** The record documents of one persisted job's runs, and what is stored of each. */
export class PersistedRuns {
    #records;
    #states;
    #stored = new Map();
    /** What is stored of the state documents of runs of another job version, by run id. */
    #blockedStates = new Map();
    /** `records` and `states` are the job's record and state documents' store sides (`chord.jobs`, `chord.job-states`). */
    constructor(records, states) {
        this.#records = records;
        this.#states = states;
    }
    /**
     * Stages run `id`'s record `record` into `writes` (rule 8: serialized now): its creation, or a new base of what is
     * stored; returns the adoption, which takes what the commit stored.
     */
    stage(id, record, writes) {
        const text = JSON.stringify(record);
        const stored = this.#stored.get(id);
        const { version, fingerprint } = RUN_RECORD;
        const value = record;
        if (stored === undefined) {
            const created = { id: 0 };
            writes.push(createDocument(this.#records.at(id), { version, fingerprint, value }, text, (made) => {
                created.id = made;
            }));
            return () => this.#stored.set(id, { id: created.id, revision: 1, version, deltasSinceBase: 0 });
        }
        writes.push(changeDocument(stored.id, stored.revision, { kind: "base", version, fingerprint, value }, text));
        return () => this.#stored.set(id, { ...stored, revision: stored.revision + 1 });
    }
    /**
     * Stages the retirement of run `id`'s record into `writes` (the run settled or was dropped), and of its state
     * document when the run is of another job version; the adoption forgets them.
     */
    stageRetire(id, writes) {
        const stored = this.#stored.get(id);
        if (stored !== undefined)
            writes.push(retireDocument(stored.id, stored.revision));
        const state = this.#blockedStates.get(id);
        if (state !== undefined)
            writes.push(retireDocument(state.id, state.revision));
        return () => {
            this.#stored.delete(id);
            this.#blockedStates.delete(id);
        };
    }
    /** Finds what is stored of run `id`'s state document (a run of another job version), keeping it for the drop. */
    async findBlockedState(id, context) {
        const found = await this.#states.find(id, context);
        if (found !== undefined)
            this.#blockedStates.set(id, found.stored);
    }
    /**
     * A run of another job version that a reload's code now takes (`retryBlocked`): its state document is the job's
     * again (read, decoded and retired with its record as any run's), no longer one to retire undecoded.
     */
    forgetBlockedState(id) {
        this.#blockedStates.delete(id);
    }
    /** Every stored record of the job, in run id order, page by page with plain reads (activation holds the line). */
    async load(context) {
        const loaded = [];
        let after;
        for (;;) {
            const keys = await this.#records.keys(after, KEYS_PAGE, context);
            for (const id of keys) {
                const document = await this.#records.read(id, context);
                if (document === undefined)
                    continue;
                const { record: stored, value, deltasSinceBase } = document;
                const found = { id: stored.id, revision: stored.revision, version: stored.version, deltasSinceBase };
                this.#stored.set(id, found);
                loaded.push({ id, record: recordOf(value), stored: found });
            }
            if (keys.length < KEYS_PAGE)
                return loaded;
            after = keys.at(-1);
        }
    }
    /** The object's documents are dropped: nothing is known of the store any more. */
    drop() {
        this.#stored.clear();
        this.#blockedStates.clear();
    }
}
//# sourceMappingURL=persisted.js.map