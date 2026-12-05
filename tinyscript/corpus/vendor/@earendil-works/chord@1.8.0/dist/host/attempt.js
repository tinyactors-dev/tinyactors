// Attempts (§6, §13, §14, §15): one activation of an object, a fresh instance each time. It is the `self` its factory
// declares with (handles to the object's documents and jobs, under its seal token); it runs the activation steps,
// each failing with its own kind; it takes the live object's calls and starts its routines and jobs; and it ends with
// its seal (slice 6a §1.3), the drain and the closes of its natives. A reload's restart drains it (decision "Reload
// restarts every affected object; old work finishes on old code"): its routines stop, it serves old work under its
// own contract, and it is sealed once that work settled. An attempt of an admitted type first runs its admission
// (`admission.ts`): it parks on the decision as on a dependency, hands its factory the admitted value, and follows
// the decision until its seal.
import { awaitWithContext, withAbortSignal, withContextValue, withTelemetry } from "../context/index.js";
import { contractData, currentVersion, grantedAt, NO_GRANTS, versionAt } from "../contracts/internal.js";
import { ChordError } from "../data/index.js";
import { asChordError, checkArgs, checkParams, invalid, openFailure, stackless } from "../data/internal.js";
import { SealToken, } from "../documents/internal.js";
import { Job } from "../jobs/internal.js";
import { appended, NO_ITEMS } from "../lists.js";
import { Derive, Source, WritableSource } from "../state/internal.js";
import { CommitFeed } from "../store/cache-commit.js";
import { checkExposedOnce } from "../store/column-set.js";
import { checkLiveQuery, LiveQuery } from "../store/live-query.js";
import { tableSqlName } from "../store/sql.js";
import { TableHandle } from "../store/table-handle.js";
import { prepareTables } from "../store/table-migration.js";
import { capped, MAX_MESSAGE, OpenSpan, spanFailed, untraced } from "../telemetry.js";
import { AdaptedMembers } from "./adapted.js";
import { Decision, refuseAdmittedJob } from "./admission.js";
import { AttemptCaches } from "./cached-table.js";
import { CallContext, withLinkedAbortSignal } from "./ctx.js";
import { Deadline } from "./deadline.js";
import { checkDependencies, ParkedLong, parkedCause, pinKeys } from "./dependencies.js";
import { OwnEventSource } from "./events.js";
import { FollowSource } from "./follow.js";
import { followedOver, followOver } from "./follow-over.js";
import { attemptNodes, checkListRule, followedReads, getsFollowed } from "./member-reads.js";
import { attachDerives, checkImplementation, contributionOf, grantedImplementation, lacking, } from "./members.js";
import { NamedQueryHandle, OwnQuery } from "./named-query.js";
import { drained, NativeHandle, } from "./native.js";
import { OPENING } from "./old-work.js";
import { OrderedSource, orderedOver, } from "./ordered-source.js";
import { OwnLiveQuery } from "./own-query.js";
import { QueryFacade } from "./query-facade.js";
import { listName, listReader, listSource, liveReader, namedBuilders, openReaders, orderedListReader, orderedSite, pagesOf, readerSite, rowsReader, tableExpected, undeclaredTable, } from "./read-declarations.js";
import { LOADING } from "./ref-state.js";
import { ReexposedEvents } from "./reference-events.js";
import { retrySource } from "./retry-on.js";
import { Routines, } from "./routines.js";
/** A parked attempt whose check found nothing to wait for: the shared answer. */
const READY = { kind: "ready" };
/** What a wait its object's holders let go of ends with (`#whileDemanded`). */
const DROPPED = Symbol("dropped");
/** A reader check its holders' demand ended: still loading, and checked again at once (its move is recorded). */
const RECHECK = { kind: "parked", shown: LOADING, firstPass: false, cause: undefined };
/** A first dependency check that did not park: the shared answer. */
const NOT_PARKED = { done: true, cause: undefined };
/** No documents declared: the shared empty map. */
const NO_DOCUMENTS = new Map();
/** No running work: the shared empty map. */
const NO_WORK = new Map();
/** Runs the bookkeeping of the work still in `work` (stuck past the drain) and forgets it. */
function cleanUp(work) {
    if (work === undefined)
        return;
    for (const [running, cleanup] of work) {
        work.delete(running);
        cleanup?.();
    }
}
/** The error of an object, or a getter, that waited `ms` without the object going live. */
export function notLive(label, ms, waitingFor) {
    const waiting = waitingFor === undefined ? "" : ` (waiting for ${waitingFor})`;
    return new ChordError({ code: "unavailable", message: `${label}: did not become live within ${ms} ms${waiting}` });
}
/**
 * One attempt of an object. Activation: factory, documents hydrated (the object's slots), tables prepared and live
 * queries run, references bound, then parked until every dependency is live (no timer: the deadline paused), then its
 * own steps: natives opened one after another, followed sources attached, members checked, derives computed; bounded
 * by the host's `readyTimeout`. Ending: sealed at once (calls aborted, its transactions refused and the one holding the
 * line discarded, its job invocations cut off), then the drain, the closes in reverse, derives and live queries
 * detached; its object releases its references. Documents and job runs stay on the object.
 */
export class Attempt {
    #object;
    /** The type its object was served as when it was made: its provider's `accepts` map its older consumers. */
    #served;
    /** What it has only for features few objects use (`AttemptExtras`), made by the first of them. */
    #extras;
    /** The object's context: the natives' closes run under it. */
    #context;
    /** Aborted when the attempt is abandoned or ends: openers, activation's waits and calls run under its signal. */
    #abort = new AbortController();
    /** The object's context under this attempt's signal, and its activation span while one is recorded. */
    #opening;
    #trace;
    /** Its activation span while it runs (none when the host records nothing); a parked attempt resumes in a new one. */
    #activation;
    /** When it parked (`performance.now()`), while it is parked: `chord.park.duration` once it leaves. */
    #parkedAt;
    /** The seal token its handles and transactions carry (the seal fence). */
    #token = new SealToken();
    /** The documents it declared, by name: "declared twice" is per attempt. Made by the first: most attempts have none. */
    #declared;
    /** Its factory's `at(key)` pins: the object holds them from its factory's return to the next one's (rule 6). */
    #pins = NO_ITEMS;
    #declaring = false;
    /** Set once it went live: its derives' failures are reported from then on (`derive_failed`). */
    #isLive = false;
    /** The checked implementation, once activation checked it. */
    #members;
    #derives = NO_ITEMS;
    /** Its followed sources, attached in declaration order after the natives. */
    #follows = NO_ITEMS;
    /**
     * Its own live queries, run at activation (after the tables are prepared; with followed members at its reader step,
     * and then only while something follows each, `OwnLiveQuery`), detached at its end.
     */
    #queries = NO_ITEMS;
    /** Its readers of named queries (`self.liveQuery`, `self.count`), opened once its dependencies are live. */
    #readers = NO_ITEMS;
    /** References this attempt declared with `self.get` (params checked), bound during activation. */
    #references = NO_ITEMS;
    /**
     * Its dependencies (`self.get` references and `self.registry` values) in declaration order: the parked cause and
     * `parked_long` name the first that blocks. Made by the first; let go after the dependency check (a live attempt
     * keeps none).
     */
    #dependencies;
    #natives = NO_ITEMS;
    /**
     * Running calls' handlers, routine calls and job runs, each with its bookkeeping (call counts, `ctx.get`
     * references): an ending attempt waits for them (the drain); the bookkeeping runs once, when its work settles or at
     * teardown for work stuck past the drain (decision "The seal fence" (4)). One map and one reaction per piece of work:
     * the call path costs no more than before the cleanups. Made by the first: an object nobody calls keeps none.
     */
    #running;
    /** What activation returns once the attempt was abandoned: a timeout, a cycle through its object, or its end. */
    #abandoned;
    /** Its dependencies while it is parked on them (the dependency check); `undefined` otherwise. */
    #parked;
    /** A dependency changed since the last check: the parked attempt checks again (one check per batch of changes). */
    #moved = false;
    /** What a parked attempt waiting for a change waits on; resolved after the change's batch. */
    #changed;
    /**
     * Its first dependency check, for a reload (its report, its predecessor's references): waited for by someone, or
     * done with why it parked (`undefined`: it did not). Made by the first who asks or by the check.
     */
    #check;
    /** An admitted type's decision, from its `admit` until its object releases it (`releaseAdmission`). */
    #decision;
    /** What its decision allowed, from its first allow on: its factory's value. */
    #admitted;
    /** What its object was last told of its decision, from the allow on: the same object means nothing changed. */
    #followed;
    constructor(object, context, trace) {
        this.#object = object;
        this.#served = object.served;
        this.#context = context;
        // Its opener's calls are known as its object's: their gate waits are the object's edges for reload cycles.
        this.#opening = withContextValue(OPENING, object, withAbortSignal(this.#abort.signal, context));
        this.#trace = trace;
    }
    document(definition) {
        this.#assertDeclaring("document");
        const what = `document "${definition.name}"`;
        this.#declared ??= new Map();
        if (this.#declared.has(definition.name))
            throw new Error(`${this.#object.label}: ${what} is declared twice`);
        if (definition.persist) {
            this.#assertPersistable(what);
            this.#object.claimDocuments("chord");
        }
        this.#declared.set(definition.name, definition);
        return this.#object.documents.declare(definition, this.#token, this);
    }
    /** `handle.at(key)`: pins `key` of `slot` while this attempt's factory's pins are held, and returns its source. */
    at(slot, key) {
        this.#assertDeclaring("document(...).at");
        this.#pins = appended(this.#pins, slot.pin(key, this.#opening));
        return slot.source(key);
    }
    table(definition) {
        this.#assertDeclaring("table");
        const object = this.#object;
        const { served, label } = object;
        const store = this.#assertPersistable(`table "${definition.name}"`);
        this.#more().tables ??= new Map();
        if (this.#extras.tables.has(definition.name))
            throw new Error(`${label}: table "${definition.name}" is declared twice`);
        checkExposedOnce(definition, [...this.#extras.tables.values()].map((declared) => declared.definition), label);
        const sqlName = tableSqlName(served.contract.name, definition.name);
        object.claimTable(sqlName);
        const owner = {
            label,
            scope: object.documents,
            assertLive: () => object.documents.assertLive(),
            fail: (error) => object.failLive(this, { kind: "broken", error }),
        };
        // The handle's rows are the definition's, typed by `C` and `K`.
        const handle = new TableHandle(definition, sqlName, store, owner);
        this.#extras.tables.set(definition.name, handle);
        return handle;
    }
    query(table, q, limit) {
        this.#assertDeclaring("query");
        const { host, label } = this.#object;
        // Plugin code may pass any table: only a handle this attempt declared is taken (its object's own table).
        const handle = table;
        if (handle instanceof NamedQueryHandle)
            throw tableExpected(label);
        if (!(handle instanceof TableHandle) || this.#extras?.tables?.get(handle.definition.name) !== handle) {
            throw undeclaredTable(label, "query");
        }
        checkLiveQuery(handle.definition, q, limit, label);
        const owner = {
            label,
            report: (error) => host.report({ kind: "query_failed", object: label, query: handle.definition.name, error }),
        };
        const { rows } = handle.definition;
        // The owner's window: its value the rows themselves.
        const live = new LiveQuery({ store: handle.store, batch: host.batch }, owner, {
            kind: "rows",
            // Checked above: a positive integer.
            range: { limit: limit },
            present: (items) => items,
        });
        const target = {
            // The query is of `handle`'s table (checked above); every column of the row is read.
            spec: { query: q, table: handle.sql.table, projection: {}, owner: handle },
            // The owner's own window: nobody shares it.
            sharing: undefined,
            // A table's rows hold its columns' values: scalars and JSON.
            decode: (stored, context) => rows.decode(stored, context),
        };
        this.#queries = appended(this.#queries, new OwnLiveQuery(live, target, owner));
        // Its rows are the table's, typed by `C`.
        return live;
    }
    cache(table, spec) {
        this.#assertDeclaring("cache");
        const { label } = this.#object;
        // Plugin code may pass any table: only a handle this attempt declared is taken (its object's own table).
        if (!(table instanceof TableHandle) || this.#extras?.tables?.get(table.definition.name) !== table) {
            throw undeclaredTable(label, "cache");
        }
        this.#more().caches ??= new AttemptCaches(table.store, this.#commitFeed());
        // The spec is checked against the table's columns; its rows and reads are typed by `StoreSelf.cache`'s forms.
        const { definition, sql } = table;
        return this.#extras.caches.declare(definition, sql.table, spec, label);
    }
    subscribeCommit(listener) {
        this.#assertDeclaring("subscribeCommit");
        this.#commitFeed().listen(listener);
    }
    /** Its caches' commit feed, made by the first `self.cache` or `self.subscribeCommit`. */
    #commitFeed() {
        const more = this.#more();
        more.commits ??= new CommitFeed();
        return more.commits;
    }
    queries(table, options, builders) {
        this.#assertDeclaring("queries");
        const { label } = this.#object;
        // Plugin code may pass any table: only a handle this attempt declared is taken (its object's own table).
        const handle = table;
        if (!(handle instanceof TableHandle) || this.#extras?.tables?.get(handle.definition.name) !== handle) {
            throw undeclaredTable(label, "queries");
        }
        // The mapping is the plugin's, typed by the table's rows; Chord hands it decoded rows.
        const mapped = options;
        const named = namedBuilders(label, builders).map(({ name, builder, args }) => [name, new OwnQuery(label, name, handle, builder, mapped, args)]);
        // One named query per builder, typed by the mapping's items and the builders' arguments.
        return Object.fromEntries(named);
    }
    liveQuery(query, args, range) {
        this.#assertDeclaring("liveQuery");
        const { reader, source } = rowsReader(this.#readerSite(), query, args, range);
        this.#readers = appended(this.#readers, reader);
        // Its value is what `present` builds from the query's items.
        return source;
    }
    count(query, args) {
        this.#assertDeclaring("count");
        const { reader, source } = liveReader(this.#readerSite(), "count", query, args, { kind: "count" });
        this.#readers = appended(this.#readers, reader);
        // A count's value is its number.
        return source;
    }
    list(name, sources, options) {
        this.#assertDeclaring("list");
        const { host, label } = this.#object;
        const pages = pagesOf(label, options);
        const source = listSource(label, sources);
        // Checked last: a list refused for another reason does not take its name.
        this.#more().listed ??= new Set();
        const listed = listName(label, name, this.#extras.listed);
        const memory = this.#object.listMemory(listed);
        const serving = () => !this.#token.sealed;
        const { reader, list } = source.kind === "ordered"
            ? orderedListReader(orderedSite(host, label, () => this.dependencyMoved()), listed, source.member, pages, memory, serving)
            : listReader(this.#readerSite(), listed, source.source, pages, memory, serving);
        this.#readers = appended(this.#readers, reader);
        // Its value is `{ rows, moreAfter }` of the query's items, or of the ordered member's rows.
        const value = list;
        return pages.kind === "whole" ? { value } : { value, more: (ctx) => list.more(ctx) };
    }
    ordered(first, second, third) {
        this.#assertDeclaring("ordered");
        const { host, label } = this.#object;
        // The forms differ by their second argument: an attach after the input, else the options. Either observer's calls
        // are a value and ops on it: the source reads the ops as splices or takes it whole.
        const over = typeof second === "function";
        const attaching = over
            ? { kind: "over", over: orderedOver(first, label), attach: second }
            : { kind: "fixed", attach: first };
        const options = over ? third : second;
        const source = new OrderedSource(attaching, {
            label,
            // Its attachments run as the live object's work: no activation span, no opener mark.
            context: withAbortSignal(this.#abort.signal, this.#context),
            metrics: host.metrics,
            batch: host.batch,
            report: (error) => host.report({ kind: "follow_failed", object: label, error }),
        }, options?.project);
        this.#more().ordered = appended(this.#extras.ordered ?? NO_ITEMS, source);
        // Its rows are the runtime's or their projections, `T`.
        return source;
    }
    /** Where this attempt's readers live. */
    #readerSite() {
        const { host, label } = this.#object;
        return readerSite(host, label, () => this.dependencyMoved());
    }
    derive(sources, compute) {
        this.#assertDeclaring("derive");
        // The values are the sources' values, in order; the result is `T`.
        const derive = new Derive(sources, compute, this.#object.host.batch);
        this.#derives = appended(this.#derives, derive);
        return derive;
    }
    get(Type, params) {
        this.#assertDeclaring("get");
        const { host } = this.#object;
        const checked = checkParams(Type, params, this.#opening);
        const binding = host.reference(Type, this.#object, this.#caller(), {});
        this.#references = appended(this.#references, { binding, contract: Type, params: checked });
        this.#dependencies = appended(this.#dependencies ?? NO_ITEMS, { kind: "reference", binding });
        // The binding was built from `Type`'s members.
        return binding.reference;
    }
    registry(R) {
        this.#assertDeclaring("registry");
        const value = this.#object.host.registryRecord(R.name).value(R.version);
        this.#dependencies = appended(this.#dependencies ?? NO_ITEMS, { kind: "registry", value });
        // Its values are the composition as `R`'s version has it, `V`.
        return value;
    }
    writable(initial) {
        this.#assertDeclaring("writable");
        const owner = {
            context: this.#context,
            assertUsable: () => {
                if (this.#token.sealed)
                    throw this.#object.ended();
            },
        };
        const writable = new WritableSource(initial, owner, this.#object.host.batch);
        this.#declarations().writables.push(writable);
        return writable;
    }
    events() {
        this.#assertDeclaring("events");
        const object = this.#object;
        this.#more().sourceOwner ??= {
            events: object.host.events,
            sealed: () => (this.#token.sealed ? object.ended() : undefined),
        };
        const source = new OwnEventSource(this.#extras.sourceOwner);
        this.#extras.sources = appended(this.#extras.sources ?? NO_ITEMS, source);
        // Its values are `T`: JSON the object emits, never validated (as state).
        return source;
    }
    retryOn(...sources) {
        this.#assertDeclaring("retryOn");
        const { retrySources } = this.#declarations();
        for (const source of sources)
            retrySources.push(retrySource(source, this.#object.label));
    }
    contribute(R, value) {
        this.#assertDeclaring("contribute");
        const { served, label } = this.#object;
        // R21: the types allow it only to host-lifetime objects; plugin code is bundled without type checks.
        if (served.kind !== "local" || !served.hostLifetime) {
            throw new Error(`${label}: self.contribute is valid only in a local type with empty params`);
        }
        const { declared } = this.#declarations();
        if (declared.some(({ registry }) => registry.name === R.name)) {
            throw new Error(`${label}: registry ${R.name} is contributed to twice`);
        }
        declared.push({ registry: R, value });
    }
    open(open, close, options = {}) {
        this.#assertDeclaring("open");
        const { host, label } = this.#object;
        const closeTimeout = options.closeTimeout ?? host.timeouts.close;
        const owner = {
            object: label,
            type: this.#object.served.contract.name,
            position: this.#natives.length + 1,
            context: this.#context,
            telemetry: host.telemetry,
            host: host.spanHost,
            report: (error) => host.report(error),
        };
        const native = new NativeHandle(open, close, closeTimeout, owner);
        this.#natives = appended(this.#natives, native);
        return native;
    }
    tx(fn, context) {
        return this.#object.documents.tx(fn, this.#token, context);
    }
    follow(first, attach) {
        this.#assertDeclaring("follow");
        const object = this.#object;
        const { host, label } = object;
        // The source holds what the runtime gives it, `T`, as Chord's JSON sources do; the forms differ by their arity.
        const attached = attach === undefined
            ? first
            : followOver(followedOver(first, label), attach, {
                label,
                // Its later attachments run as the live object's work: no activation span, no opener mark.
                context: withAbortSignal(this.#abort.signal, this.#context),
                metrics: host.metrics,
                live: () => this.#isLive,
                waiting: (what) => {
                    if (what !== undefined || this.#extras !== undefined)
                        this.#more().followWaitingFor = what;
                },
                report: (error) => host.report({ kind: "follow_failed", object: label, error }),
            });
        const owner = { label, context: this.#context, ended: (end) => this.#followEnded(end) };
        const source = new FollowSource(attached, owner, host.batch);
        this.#follows = appended(this.#follows, source);
        return source;
    }
    on(source, fn) {
        this.#assertDeclaring("on");
        this.#more().routines ??= new Routines();
        this.#extras.routines.on(source, fn);
    }
    onLive(fn) {
        this.#assertDeclaring("onLive");
        this.#more().routines ??= new Routines();
        this.#extras.routines.onLive(fn);
    }
    job(definition, implementation) {
        this.#assertDeclaring("job");
        const object = this.#object;
        refuseAdmittedJob(this.#served, object.label);
        this.#more().jobs ??= new Map();
        if (this.#extras.jobs.has(definition.name)) {
            throw new Error(`${object.label}: job "${definition.name}" is declared twice`);
        }
        if (definition.persist !== undefined) {
            this.#assertPersistable(`job "${definition.name}"`);
            object.claimDocuments("chord.jobs");
            object.claimDocuments("chord.job-states");
        }
        const owner = {
            host: object.host,
            caller: this.#caller(),
            context: this.#context,
            signal: this.#abort.signal,
            token: this.#token,
            documents: object.documents,
            admit: (running, cleanup) => {
                this.#running ??= new Map();
                this.#admit(this.#running, running, cleanup);
            },
            admitRun: (running, cleanup) => {
                this.#more().runs ??= new Map();
                this.#admit(this.#extras.runs, running, cleanup);
            },
        };
        // The job keeps its runs as JSON and calls the implementation with them; the handle types them again.
        const records = object.jobRecords(definition);
        const job = new Job(records, implementation, owner);
        this.#extras.jobs.set(definition.name, job);
        return job;
    }
    /**
     * Activates once `ending` (the previous instance's) has finished; `readyTimeout` bounds both (an attempt abandoned
     * while it waits has opened nothing). An admitted type's admission runs before that wait (slice 14 §2.2): only its
     * factory waits for the previous instance's teardown.
     */
    async activate(ending) {
        this.#startActivation(this.#trace.trigger);
        const { ready } = this.#object.host.timeouts;
        const deadline = new Deadline(ready, () => {
            const error = notLive(this.#object.label, ready, this.#extras?.followWaitingFor);
            this.abandon({ kind: "failed", cause: { kind: "transient", error } });
        });
        try {
            const served = this.#served;
            if (served.kind === "remote" && served.admission !== undefined) {
                const refused = await this.#runAdmission(served.admission, deadline);
                if (refused !== undefined)
                    return refused;
                this.#activation?.span.addEvent("chord.admit", { outcome: "allow" });
            }
            if (ending !== undefined) {
                try {
                    await awaitWithContext(ending, this.#opening);
                }
                catch {
                    // An ending never rejects: only an abandonment (the deadline) ends this wait early.
                    return this.#abandoned;
                }
            }
            return await this.#activate(deadline);
        }
        finally {
            deadline.clear();
            // Ended before its first dependency check (its factory threw, it was abandoned): nothing parked.
            this.#settleCheck(undefined);
        }
    }
    /**
     * The admission phase (slice 14 §2.2): one microtask after its start (a seal's flush has ended by then), `admit`
     * declares against this attempt's decision, whose requests are bound at once (its object then lets its
     * predecessors' go). The attempt parks on them, and on a denial showing `failed { denied }`, with no timer, and goes
     * on with the first allow. Resolves `undefined` once allowed, else with how the attempt ends.
     */
    async #runAdmission(admission, deadline) {
        await undefined;
        if (this.#abandoned !== undefined)
            return this.#abandoned;
        const object = this.#object;
        const decision = new Decision({
            host: object.host,
            label: object.label,
            caller: this.#caller(),
            dependent: object,
            version: currentVersion(this.#served.contract),
            moved: () => this.#admissionMoved(),
        });
        try {
            // A remote object's identity has its principal.
            decision.declare((self) => admission.admit(object.params, object.principal, self), this.#opening);
        }
        catch (error) {
            decision.release();
            return this.#broken(error);
        }
        this.#decision = decision;
        object.admitting(this);
        return this.#park(decision.dependencies, (long) => this.#decide(decision, long), deadline);
    }
    /** One check of its admission while it parks on it: allowed, it goes on; denied, it shows `failed { denied }`. */
    async #decide(decision, long) {
        this.#admitted = undefined;
        const verdict = await decision.settle(long, this.#opening);
        if (verdict.kind === "allow") {
            this.#admitted = verdict;
            this.#followed = verdict;
            return READY;
        }
        if (verdict.kind !== "deny")
            return verdict;
        const cause = { kind: "denied", error: verdict.error };
        const activation = this.#activation;
        if (activation !== undefined && !activation.ended)
            activation.span.addEvent("chord.admit", { outcome: "deny" });
        return { kind: "parked", shown: { kind: "failed", cause, retryAt: undefined }, firstPass: true, cause };
    }
    /**
     * Something its admission reads changed. While it still decides, its parked check runs again. From its allow on it
     * follows the decision (slice 14 §2.2, "Watch"), live, opening its natives or draining for a reload alike: an equal
     * decision changes nothing; anything else (another value, a denial, a source that failed or ended) is its object's
     * to act on, which seals it at once and admits afresh. It goes on following after its own failure, so its failed
     * object still shows a denial; a later attempt's admission takes over once it bound.
     */
    #admissionMoved() {
        if (this.#admitted === undefined) {
            this.dependencyMoved();
            return;
        }
        const verdict = this.#decision.now(this.#opening);
        if (verdict === this.#followed)
            return;
        this.#followed = verdict;
        this.#object.readmit(this, verdict);
    }
    /** What its admission allowed (its factory's value); `undefined` before its first allow and without an admission. */
    get admitted() {
        return this.#admitted;
    }
    /** Whether it was sealed: its object lets a sealed attempt's admission go once a later one bound its requests. */
    get sealed() {
        return this.#token.sealed;
    }
    /** Releases what its admission declared (its references, registry reads, derives and live queries); once. */
    releaseAdmission() {
        this.#decision?.release();
    }
    /** Its current (or last) activation span; `undefined` when the host records nothing. */
    get activationSpan() {
        return this.#activation?.span;
    }
    /**
     * Its activation's outcome, as its object took it: its span ends with it (a failure's error and a transient one's
     * backoff an event). An attempt still parked (its span ended `parked`) that fails or ends there records it in a short
     * span linked to the parked one, as its resumed steps would run in one (review L4).
     */
    activated(outcome) {
        const current = this.#activation;
        if (current === undefined)
            return;
        if (current.ended) {
            if (outcome.kind === "live")
                return;
            this.#startActivation(current.span);
        }
        const activation = this.#activation;
        const { span } = activation;
        if (outcome.kind === "failed") {
            spanFailed(span, "activation_failed", outcome.cause.error);
            if (outcome.retryAt !== undefined)
                span.addEvent("chord.retry", { backoff: Math.max(0, outcome.retryAt - Date.now()) });
        }
        span.setAttributes({ outcome: outcome.kind });
        activation.end();
    }
    /**
     * Starts an activation span on the host's adapter linked to `link` (none when it records nothing); the activation's
     * steps (its natives' opens, its references' holds) run under it.
     */
    #startActivation(link) {
        const { host, served, label } = this.#object;
        if (untraced(host.telemetry))
            return;
        const attributes = {
            "chord.host": host.spanHost,
            type: served.contract.name,
            object: capped(label),
            attempt: this.#trace.attempt,
        };
        const activation = new OpenSpan(host.telemetry, "chord.activate", attributes);
        if (!untraced(link))
            activation.span.addLink({ context: link });
        this.#activation = activation;
        this.#opening = withTelemetry(activation.span, this.#opening);
    }
    /** It parked showing `shown`: its activation span ends `parked` with the cause as an event. */
    #parkedOn(shown) {
        this.#parkedAt ??= performance.now();
        const activation = this.#activation;
        if (activation === undefined || activation.ended)
            return;
        const cause = shown.kind === "failed" ? shown.cause.error.message.slice(0, MAX_MESSAGE) : "loading";
        activation.span.addEvent("chord.park", { cause });
        activation.span.setAttributes({ outcome: "parked" });
        activation.end();
    }
    /** It leaves its parking (its dependencies live, or abandoned): its park's duration is recorded. */
    #parkEnded() {
        if (this.#parkedAt === undefined)
            return;
        this.#object.host.metrics.histogram("chord.park.duration").record(performance.now() - this.#parkedAt);
        this.#parkedAt = undefined;
    }
    /**
     * Abandons the activation with `outcome` (once): its waits stop and the openers' and calls' contexts are aborted,
     * their signal remembered by its token first: a transaction its own end cancels is not reported. A facade stops
     * serving its re-exposed named queries (`#endFacade`).
     */
    abandon(outcome) {
        if (this.#abandoned !== undefined)
            return;
        this.#abandoned = outcome;
        const reason = outcome.kind === "ended" ? outcome.error : outcome.cause.error;
        this.#token.endsWith(this.#abort.signal);
        this.#abort.abort(reason);
        this.#stopRoutines(reason);
        this.#endFacade();
    }
    /**
     * A followed runtime ended its observer (R4): `failed` fails this attempt `transient`, live or activating; `ended`
     * does only while it activates (it would go live over a source that ended). An activation that already returned
     * fails as it goes live.
     */
    #followEnded(end) {
        if (end.kind === "ended" && this.#isLive)
            return;
        const { label } = this.#object;
        const error = end.kind === "failed"
            ? asChordError(end.error, label)
            : new ChordError({ code: "unavailable", message: `${label}: a followed source ended while it activated` });
        if (this.#isLive) {
            this.#object.failLive(this, { kind: "transient", error });
            return;
        }
        this.#more().endedEarly ??= error;
        this.abandon({ kind: "failed", cause: { kind: "transient", error } });
    }
    /** The object went live: its jobs take starts and its routines start, in this turn; both stop when it is sealed. */
    live() {
        this.#isLive = true;
        for (const follow of this.#follows)
            follow.live();
        const early = this.#extras?.endedEarly;
        if (early !== undefined) {
            this.#object.failLive(this, { kind: "transient", error: early });
            return;
        }
        for (const job of this.#extras?.jobs?.values() ?? NO_ITEMS)
            job.live();
        const routines = this.#extras?.routines;
        if (routines !== undefined)
            this.#startRoutines(routines);
    }
    /** Starts its `routines`, unless it was sealed meanwhile. */
    #startRoutines(routines) {
        if (this.#abandoned !== undefined || this.#extras?.reloaded?.routinesStopped === true)
            return;
        const { host, label } = this.#object;
        const run = { abort: new AbortController(), calls: new Map() };
        this.#more().routineRun = run;
        routines.start({
            label,
            type: this.#object.served.contract.name,
            host,
            caller: this.#caller(),
            context: withAbortSignal(run.abort.signal, this.#context),
            admit: (running, cleanup) => this.#admit(run.calls, running, cleanup),
        });
    }
    /**
     * Its routines stop with `reason` (or may not start any more: `#startRoutines` asks the abandonment too), their
     * signal remembered by its token first: a transaction this stop cancels is not reported.
     */
    #stopRoutines(reason) {
        const run = this.#extras?.routineRun;
        if (run === undefined || run.abort.signal.aborted)
            return;
        this.#token.endsWith(run.abort.signal);
        run.abort.abort(reason);
    }
    /** Its routines stop (their ctx aborted); their running calls are waited for by the drain. */
    stopRoutines() {
        this.#reload().routinesStopped = true;
        this.#stopRoutines(stackless({ code: "released", reason: "ended", message: `${this.#object.label}: reloaded` }));
    }
    /**
     * A restart drains it: from now on it serves old work (calls caused by calls on old attempts, routed by its object)
     * until its seal, counted as the host's old work.
     */
    beginDrain() {
        this.#reload().callsDrained = true;
        this.#object.host.oldWork.open();
    }
    /** Whether a restart drains it and it is not sealed yet: old work runs on it. */
    get draining() {
        return this.#extras?.reloaded?.callsDrained === true && this.#abandoned === undefined;
    }
    /**
     * Waits until no call or routine call runs on it, routed old work included (it joins while the drain runs), or until
     * `due` (`Date.now()` time; `drain_timeout` reported). Its end's drain then waits for them no more.
     */
    async drainCalls(due) {
        const { host, label } = this.#object;
        for (;;) {
            const calls = [...(this.#running ?? NO_WORK).keys(), ...(this.#extras?.routineRun?.calls ?? NO_WORK).keys()];
            if (calls.length === 0)
                return;
            const left = due - Date.now();
            if (left <= 0 || (await drained(calls, calls.length, left)) === "timeout") {
                host.report({ kind: "drain_timeout", object: label });
                return;
            }
        }
    }
    /** The type it was made with: its contract and provider (old work and its consumers use it by that contract). */
    get served() {
        return this.#served;
    }
    /** A reload started it: once live, its object retries its blocked job runs (slice 7b §8). */
    startedByReload() {
        this.#reload().started = true;
    }
    /** Whether a reload started it. */
    get reloadStarted() {
        return this.#extras?.reloaded?.started === true;
    }
    /** What a reload did to it, made by the first such step. */
    #reload() {
        const more = this.#more();
        more.reloaded ??= { started: false, callsDrained: false, routinesStopped: false };
        return more.reloaded;
    }
    /** Whether its factory declared job `name`. */
    declaresJob(name) {
        return this.#extras?.jobs?.has(name) === true;
    }
    /** Whether its factory opens natives (`self.open`): a restart's contributions then leave at its seal (F-b). */
    get opensNatives() {
        return this.#natives.length > 0;
    }
    /**
     * Its first dependency check: why it parked (`parkedCause`), `undefined` when it went on (its dependencies live) or
     * its activation ended before (its predecessor's references are released once it is done).
     */
    get checked() {
        const check = this.#check;
        if (check?.done === true)
            return Promise.resolve(check.cause);
        if (check !== undefined)
            return check.waiting.promise;
        const waiting = Promise.withResolvers();
        this.#check = { done: false, waiting };
        return waiting.promise;
    }
    /** Its first dependency check is done: parked for `cause`, or not (once). */
    #settleCheck(cause) {
        const check = this.#check;
        if (check?.done === true)
            return;
        // Not parked (most attempts): the shared answer, nothing made.
        this.#check = cause === undefined ? NOT_PARKED : { done: true, cause };
        check?.waiting.resolve(cause);
    }
    /** Whether it is parked on its dependencies (the dependency check runs). */
    get isParked() {
        return this.#parked !== undefined;
    }
    /** Its contributions, resolved by its activation: in the registries' tables while its object is live. */
    get contributions() {
        return this.#extras?.registryDeclarations?.contributions ?? NO_ITEMS;
    }
    /**
     * The names its admission granted (slice 15 §1.2): a remote object's ticks its caller has and the members they give (D149);
     * none for a local object and a type without an admission.
     */
    get granted() {
        return this.#admitted?.granted ?? NO_GRANTS;
    }
    /** The state members, as Chord follows them. */
    get stateMembers() {
        return this.#members.state;
    }
    /**
     * Calls a method for `caller`, bound at `version`: a method it lacks fails first, `forbidden` for a grantable one
     * not granted, `invalid/member` for any other (for an older version after its table's checks), then the arguments
     * are checked against that version (L1) and, for an older one (Q10), mapped forwards, the handler's result mapped
     * back, or the provider's replacement of a removed
     * method run instead; a refused method fails `contract_mismatch`. The handler runs under a ctx aborted by the caller
     * and by this attempt's end, admitted to the drain before it runs. Either rejects the caller at once; the handler
     * runs on, its transactions refused, and the drain waits for it. Its `ctx.get` references are released when it
     * settles. Measured choices (fix round 2): one body for every version (with the shared part in a helper method, a
     * call over a link was about 10% slower in the links benchmark), and no `async` (a check's throw is returned as a
     * rejection; as an async function a local call allocated about 250 B more).
     */
    call(method, args, context, caller, version, parent) {
        let checked;
        let handler;
        try {
            context.abortSignal?.throwIfAborted();
            // Its own served type: an old attempt answers old work by the contract it was made with.
            const served = this.#served;
            const own = this.#members.methods.get(method);
            // A method its caller's version marks grantable and it was not granted is refused before any mapping or
            // replacement runs, also one removed since.
            const at = own === undefined ? versionAt(served.contract, version) : undefined;
            const refused = at?.grantable.has(method)
                ? !grantedAt(served.contract, version, this.granted).has(method)
                : version === served.contract.version;
            if (at !== undefined && refused)
                throw lacking(this.#object.label, served.contract, method, "method", at);
            checked = checkArgs(served.provider, method, args, version, context);
            const call = checked.kind === "call" ? checked.call : undefined;
            // The provider's own code over this attempt's members (kept since its provider replaces a method): calls
            // through them run directly, with no admission, argument check or count.
            handler = call !== undefined ? (callArgs, ctx) => call(callArgs, ctx, this.#extras.current) : own;
            if (handler === undefined)
                throw lacking(this.#object.label, served.contract, method, "method");
        }
        catch (error) {
            return Promise.reject(error);
        }
        const { host, served } = this.#object;
        const linked = withLinkedAbortSignal(this.#abort.signal, context);
        const callContext = linked.context;
        // A local object's handlers act as the host, its principal and its incarnation (§4); a remote one's as their
        // caller. The caller stays the reference's (presence, §19).
        const acting = served.kind === "remote" ? caller : { principal: host.principal, incarnation: host.incarnation };
        // Its span only when something records (§30: nothing else is made per call).
        const span = !served.traced || untraced(parent) ? undefined : this.#methodSpan(parent, method, acting, context);
        const ctx = new CallContext(span === undefined ? callContext : withTelemetry(span.span, callContext), acting, host, this);
        // Admitted to the drain before the handler runs: the handler may end its own object before it returns.
        const running = Promise.withResolvers();
        host.count("calls", 1);
        host.metrics.upDownCounter("chord.calls.in_flight").add(1);
        this.#running ??= new Map();
        this.#admit(this.#running, running.promise, () => {
            host.count("calls", -1);
            host.metrics.upDownCounter("chord.calls.in_flight").add(-1);
            linked.release();
            ctx.settle();
        });
        span?.endWhen(running.promise, "method_failed", callContext.abortSignal);
        // Plugin code, not type-checked: a synchronous throw or a plain value becomes the promise. Constants: the closure
        // captures them, not the `let`s above.
        const run = handler;
        const runArgs = checked.args;
        (async () => run(runArgs, ctx))().then(running.resolve, running.reject);
        const settled = awaitWithContext(running.promise, callContext);
        if (checked.kind === "call" || checked.result === undefined)
            return settled;
        // The handler's result is the current version's: its mapping back is the provider's (results are not validated).
        const back = checked.result;
        return settled.then((result) => back(result));
    }
    /** The `chord.method` span of a call of `method` acting as `acting`, under `parent`. */
    #methodSpan(parent, method, acting, context) {
        const { host, served, label } = this.#object;
        return new OpenSpan(parent, "chord.method", {
            "chord.host": host.spanHost,
            type: served.contract.name,
            member: method,
            object: capped(label),
            "principal.kind": capped(acting.principal?.kind ?? "none"),
            ...host.principalAttributes(acting.principal, context),
        });
    }
    /**
     * The keyed member `member`'s ultimate slot (slice 6a §12, rule 22: through re-exposures); an unknown one fails
     * `invalid/member`.
     */
    keyedMember(member) {
        const keyed = this.#members.keyed.get(member);
        if (keyed === undefined)
            throw invalid("member", `${this.#object.label} has no keyed member "${member}"`);
        return keyed.kind === "own" ? keyed.slot : keyed.binding.keyedSlot(keyed.member);
    }
    /**
     * Where the named query `name` of its `queries` member `member` stands: its own declaration, or through a re-exposed
     * member what its reference resolves (through every facade, as `keyedMember`); an unknown one fails `invalid/member`.
     */
    resolveQuery(member, name) {
        const queries = this.#members.queries.get(member);
        if (queries?.kind === "reexposed")
            return queries.binding.resolveQuery(queries.member, name);
        const query = queries?.queries.get(name);
        if (query === undefined) {
            return { kind: "failed", error: invalid("member", `${this.#object.label} has no query "${member}.${name}"`) };
        }
        return query.resolve();
    }
    /** Where its `cached` member `member` stands (ERNDL-1354): its own caches; an unknown one fails `invalid/member`. */
    resolveCached(member) {
        const caches = this.#members.cached.get(member);
        if (caches === undefined) {
            return { kind: "failed", error: invalid("member", `${this.#object.label} has no cached member "${member}"`) };
        }
        return { kind: "caches", caches };
    }
    /** Where its ordered member `member` stands (ERNDL-1317): its own source; an unknown one fails `invalid/member`. */
    resolveOrdered(member) {
        const source = this.#members.ordered.get(member);
        if (source === undefined) {
            return { kind: "failed", error: invalid("member", `${this.#object.label} has no ordered member "${member}"`) };
        }
        return { kind: "source", source };
    }
    /** The keyed members as checked: what each is (`KeyedBinding`), for the keys its object holds across attempts. */
    get keyedMembers() {
        return this.#members.keyed;
    }
    /**
     * State member `member` as a consumer of `version` follows it: its own member at its version, else its shared mapping
     * for that version (`AdaptedMembers`); `invalid/member` for one it lacks, `contract_mismatch` for a version or
     * member its provider refuses.
     */
    memberAt(member, version) {
        if (version === this.#served.contract.version)
            return this.member(member);
        return this.#adaptedAt(version).member(member);
    }
    /** How a consumer of `version` reads keyed member `member`'s documents: mapped when older (`undefined`: as they are). */
    keyMapping(member, version) {
        if (version === this.#served.contract.version)
            return undefined;
        return this.#adaptedAt(version).keyed(member);
    }
    /**
     * Pins `key` of keyed member `member` on this instance, loaded (its own slot's document, or the re-exposed reference's
     * key), as a consumer of `version` reads it (mapped when older); `release` lets it go.
     */
    async pinKey(member, key, version, context) {
        const keyed = this.#members.keyed.get(member);
        if (keyed === undefined)
            throw invalid("member", `${this.#object.label} has no keyed member "${member}"`);
        const raw = keyed.kind === "own"
            ? await pinned(keyed.slot, key, context)
            : await keyed.binding.pinKey(keyed.member, key, context);
        if (version === this.#served.contract.version)
            return raw;
        try {
            const mapped = this.#adaptedAt(version).key(member, raw.source);
            return {
                source: mapped.source,
                release: () => {
                    mapped.release();
                    raw.release();
                },
            };
        }
        catch (error) {
            raw.release();
            throw error;
        }
    }
    /** No consumer of `version` is left: its shared mapping goes. */
    dropVersion(version) {
        const adapted = this.#extras?.adapted?.get(version);
        if (adapted === undefined)
            return;
        this.#extras.adapted.delete(version);
        adapted.detach(this.#object.ended());
    }
    /** Why its provider refuses consumers of `version` (`refusal`), found once per version; `undefined` when it serves them. */
    refusalAt(version) {
        return version === this.#served.contract.version ? undefined : this.#adaptedAt(version).refused;
    }
    /** Its mapping for `version`, made by the first use, reading this instance's own members and provider. */
    #adaptedAt(version) {
        this.#more().adapted ??= new Map();
        let adapted = this.#extras.adapted.get(version);
        if (adapted === undefined) {
            const { host, label } = this.#object;
            adapted = new AdaptedMembers({
                served: this.#served,
                granted: this.granted,
                label,
                batch: host.batch,
                member: (name) => this.member(name),
                event: (name) => this.#members?.events.get(name),
                report: (member, error) => host.report({ kind: "derive_failed", object: label, member, error }),
                reportEvent: (member, error) => host.report({ kind: "event_mapping_failed", object: label, member, version, error }),
                metrics: host.metrics,
            }, version);
            this.#extras.adapted.set(version, adapted);
        }
        return adapted;
    }
    /**
     * Event member `member`'s node as a binding of `version` taps it: its own at its version, else its shared mapping
     * for that version; `undefined` for one it lacks (not granted, or removed since that version), before the members
     * check, and for a version its provider does not serve.
     */
    eventNode(member, version) {
        if (version === this.#served.contract.version)
            return this.#members?.events.get(member);
        return this.#adaptedAt(version).event(member);
    }
    /** The state member `member`, as Chord follows it; one it lacks fails (`forbidden` when not granted). */
    member(member) {
        const source = this.#members.state.get(member);
        if (source === undefined)
            throw lacking(this.#object.label, this.#served.contract, member, "state member");
        return source;
    }
    /**
     * Ends the attempt at once (the seal fence): calls, openers and routines aborted with `error` (their callers
     * rejected with it), its transactions refused and the one holding the line discarded, its job invocations cut off
     * (an in-memory run ends `aborted` with `runs` as its reason: `reload` for a native restart, slice 7b §8); documents
     * stay readable.
     */
    seal(error, runs = "restart") {
        // A drained old attempt stops counting as old work at its seal (once: an abandoned attempt is not draining).
        if (this.draining)
            this.#object.host.oldWork.close();
        this.abandon({ kind: "ended", error });
        const { documents } = this.#object;
        documents.fence(this.#token);
        for (const job of this.#extras?.jobs?.values() ?? NO_ITEMS)
            job.seal(error, runs);
    }
    /**
     * A facade that stops (D115: sealed, failed or ended): its follows of its sources end, and its holders learn that its
     * re-exposed members stopped serving: the readers that read through it keep their last values until its successor's
     * are told (one that never read through it has nothing to keep).
     */
    #endFacade() {
        const facade = this.#extras?.facade;
        if (facade === undefined)
            return;
        this.#extras.facade = undefined;
        facade.stop();
        this.#object.queriesChanged({ kind: "gone", members: facade.members });
    }
    /**
     * Tears a sealed attempt down: waits for its running handlers, routine calls and runs up to the host's
     * `closeTimeout` (the drain), then closes its natives in reverse with `reason`. Resolves with the closes that threw.
     */
    async close(reason) {
        const { host, label } = this.#object;
        if ((await this.#drained()) === "timeout")
            host.report({ kind: "drain_timeout", object: label });
        // The close writer: the persisted runs the seal stopped, and the held state changes (slice 6b §4.2).
        for (const job of this.#extras?.jobs?.values() ?? NO_ITEMS)
            await job.writeAtClose(this.#context);
        // Work stuck past the drain keeps running, but no longer counts as a call or holds its `ctx.get` references.
        cleanUp(this.#running);
        cleanUp(this.#extras?.routineRun?.calls);
        cleanUp(this.#extras?.runs);
        const failures = [];
        for (const native of [...this.#natives].reverse()) {
            const failure = await native.close(reason);
            if (failure !== undefined)
                failures.push(failure);
        }
        return failures;
    }
    /**
     * The drain at its end, bounded by `closeTimeout`: its running calls (unless a restart's `drainCalls` waited for them
     * already), routine calls and job invocations.
     */
    #drained() {
        const { close } = this.#object.host.timeouts;
        const running = this.#extras?.reloaded?.callsDrained === true ? NO_WORK : (this.#running ?? NO_WORK);
        const runs = this.#extras?.runs;
        const routineCalls = this.#extras?.routineRun?.calls;
        // Most attempts have only calls: no list is made for them.
        if (routineCalls === undefined && runs === undefined)
            return drained(running.keys(), running.size, close);
        const all = [...running.keys(), ...(routineCalls ?? NO_WORK).keys(), ...(runs ?? NO_WORK).keys()];
        return drained(all, all.length, close);
    }
    /**
     * Detaches its derives and live queries (once their object no longer needs them: reads throw `released`, their
     * watches end; no commit re-runs the queries), its followed sources (their observers detached, their watches ended)
     * and its writables (their watches ended).
     */
    detach() {
        const declarations = this.#extras?.registryDeclarations;
        const adapted = this.#extras?.adapted;
        // The object's error only for what takes it: an attempt with none of these made one for nothing (0.3 KiB).
        const takers = adapted !== undefined ||
            this.#derives.length > 0 ||
            this.#queries.length > 0 ||
            this.#readers.length > 0 ||
            this.#extras?.caches !== undefined ||
            (declarations !== undefined && declarations.writables.length > 0);
        // Left out only when no loop below runs that takes it.
        const ended = (takers ? this.#object.ended() : undefined);
        if (adapted !== undefined)
            for (const each of adapted.values())
                each.detach(ended);
        if (this.#extras !== undefined)
            this.#extras.adapted = undefined;
        this.#unfollowMembers();
        for (const derive of this.#derives)
            derive.detach(ended);
        for (const query of this.#queries)
            query.detach(ended);
        for (const reader of this.#readers)
            reader.close(ended);
        // The named queries it offered are offered no more (slice 14 §3.2): their readers' reads leave the store's
        // index before a successor prepares the tables, and read the successor's queries when it is live.
        for (const handle of this.#extras?.tables?.values() ?? NO_ITEMS)
            handle.store.reads.retire(handle);
        // Its caches are kept current no more, and their reads throw the object's error; its commit listeners go, also
        // when a factory declared some and no cache.
        this.#extras?.caches?.end(ended);
        this.#extras?.commits?.end();
        for (const follow of this.#follows)
            follow.detach();
        for (const source of this.#extras?.sources ?? NO_ITEMS)
            source.detach();
        for (const source of this.#extras?.ordered ?? NO_ITEMS)
            source.detach();
        const events = this.#members?.events;
        if (events !== undefined && events.size > 0) {
            for (const node of events.values())
                if (node instanceof ReexposedEvents)
                    node.detach();
        }
        if (declarations !== undefined)
            for (const writable of declarations.writables)
                writable.detach(ended);
    }
    /** Releases its references and registry reads. */
    releaseReferences() {
        for (const { binding } of this.#references)
            binding.release();
        const declarations = this.#extras?.registryDeclarations;
        if (declarations !== undefined)
            for (const release of declarations.reads.splice(0))
                release();
    }
    /** Its declaration of table `table` (SQL name), if it declared one. */
    declaredTable(table) {
        for (const handle of this.#extras?.tables?.values() ?? NO_ITEMS)
            if (handle.sql.table === table)
                return handle.definition;
        return undefined;
    }
    /** The activation steps; each catches its own failures with their kind (the table in slice 2's spec). */
    async #activate(deadline) {
        let implementation;
        let dependencies = NO_ITEMS;
        try {
            implementation = this.#declare();
            // Right after the factory, before anything can fail: a failed attempt keeps its wake signals.
            this.#object.retryOn(this.#extras?.registryDeclarations?.retrySources ?? NO_ITEMS);
            const { documents, host } = this.#object;
            // The load phase: no host data operation of the host runs meanwhile (its gate), so what loads is current.
            const entering = host.hostData.enter();
            if (entering !== undefined)
                await entering;
            try {
                // The object holds the pins from now on.
                const pins = this.#pins;
                this.#pins = NO_ITEMS;
                documents.hydrate(this.#declared ?? NO_DOCUMENTS, pins, this.#opening);
                const loading = documents.load(this.#opening);
                if (loading !== undefined)
                    await loading;
                // Awaited only with tables: an object without any takes no extra turn here.
                const tables = this.#extras?.tables;
                if (tables !== undefined && tables.size > 0)
                    await this.#prepareTables(tables, deadline);
                else if (host.store !== undefined)
                    this.#bindSets(NO_ITEMS, host.store);
                // Every cache loaded before the object goes live, in the gate: what loads is current (ERNDL-1354).
                const caches = this.#extras?.caches;
                if (caches !== undefined)
                    await caches.load(host.batch.reportListener, this.#opening);
                // With followed members its own queries load at its reader step, when something follows them (ERNDL-1242).
                if (currentVersion(this.#object.served.contract).followed.size === 0) {
                    for (const query of this.#queries)
                        await query.load(this.#opening);
                }
            }
            finally {
                host.hostData.leave();
            }
            // A persisted job's runs, loaded once per object: rebuilt before anything runs.
            for (const job of this.#extras?.jobs?.values() ?? NO_ITEMS)
                await job.load(this.#opening);
            for (const { binding, contract, params } of this.#references) {
                host.bind(binding, contract, params, this.#opening);
            }
            // Once all are bound: a dependency made here may have bound back to this object meanwhile.
            for (const { binding } of this.#references) {
                const { target } = binding;
                if (target !== undefined)
                    this.#object.assertNoCycle(target, this.#opening);
            }
            // Needed only up to the dependency check: a live attempt keeps none.
            dependencies = this.#dependencies ?? NO_ITEMS;
            this.#dependencies = undefined;
            for (const dependency of dependencies) {
                // Read from here until its references are released: an older version's mapping is kept meanwhile.
                if (dependency.kind === "registry")
                    this.#declarations().reads.push(dependency.value.read());
            }
        }
        catch (error) {
            return this.#broken(error);
        }
        // Parked only when something is not live yet (most activations find their dependencies live).
        if ((dependencies.length > 0 && checkDependencies(dependencies).kind !== "live") || this.#pinsKeys()) {
            const parked = await this.#park(dependencies, (long) => this.#checkDependencies(dependencies, long), deadline);
            if (parked !== undefined)
                return parked;
        }
        else {
            this.#settleCheck(undefined);
            // Its own steps start in a later turn: an object ended in the turn it was made opens nothing.
            await undefined;
        }
        // Abandoned while it waited (its object ended, a hold released at once): it checks no member and follows nothing.
        if (this.#abandoned !== undefined)
            return this.#abandoned;
        return this.#ownSteps(implementation, deadline);
    }
    /**
     * Parks until `step` finds nothing to wait for (dependency model §3), with no timer: the deadline paused,
     * `parked_long`'s report the only clock. `step` runs at every change of what the attempt waits on (after its batch):
     * its `dependencies`, a pinned key, its admission; what it finds is shown on its object. Resolves `undefined` once
     * the attempt may go on, else with how it ends: abandoned, or broken (a cycle, an ended dependency).
     */
    async #park(dependencies, step, deadline) {
        const object = this.#object;
        deadline.pause();
        this.#parked = dependencies;
        object.waitsFor(dependencies);
        // Waiters on a registry are woken when its value turns usable or its failure changes.
        const waits = [];
        for (const each of dependencies)
            if (each.kind === "registry")
                waits.push(each.value.wait(this));
        const long = new ParkedLong(object);
        try {
            for (;;) {
                this.#moved = false;
                const parking = await step(long);
                if (this.#abandoned !== undefined)
                    return this.#abandoned;
                if (parking.kind === "broken")
                    return { kind: "failed", cause: { kind: "broken", error: parking.error } };
                // Changed while it checked (its keys loaded, its admission settled): checked again.
                if (parking.kind === "ready" && !this.#moved) {
                    // Its own steps follow: `loading` until its outcome (a failure shows as the failure, not this).
                    object.unparked(this);
                    this.#unparked();
                    return undefined;
                }
                if (parking.kind === "parked") {
                    object.parked(this, parking.shown, parking.firstPass);
                    if (parking.cause !== undefined)
                        this.#settleCheck(parking.cause);
                    this.#parkedOn(parking.shown);
                }
                if (!(await this.#nextChange()))
                    return this.#abandoned;
            }
        }
        finally {
            this.#parkEnded();
            long.stop();
            for (const release of waits)
                release();
            this.#parked = undefined;
            object.waitsFor(NO_ITEMS);
            deadline.resume();
        }
    }
    /**
     * One check of its factory's dependencies while it parks on them: once all are live, the keys the factory pinned on
     * them are loaded (a failed load parks it `waiting` until the next change or a retry).
     */
    async #checkDependencies(dependencies, long) {
        const check = checkDependencies(dependencies);
        if (check.kind !== "parked")
            this.#settleCheck(undefined);
        if (check.kind === "broken")
            return check;
        if (check.kind === "parked") {
            long.blockedBy(check.blocker);
            return { kind: "parked", shown: check.shown, firstPass: check.firstPass, cause: parkedCause(check) };
        }
        const pinned = await pinKeys(this.#bindings(), long, this.#opening);
        return pinned === undefined ? READY : { kind: "parked", shown: pinned, firstPass: true, cause: undefined };
    }
    /** The references its factory declared. */
    #bindings() {
        return this.#references.map(({ binding }) => binding);
    }
    /** Its dependencies are live after it parked: its own steps run in a new activation span, linked to the parked one. */
    #unparked() {
        this.#parkEnded();
        const parked = this.#activation;
        if (parked?.ended)
            this.#startActivation(parked.span);
    }
    /**
     * Waits for the next change of a dependency (at once when one came during the check); `false` when the attempt was
     * abandoned meanwhile (its end, the only thing that stops the wait).
     */
    async #nextChange() {
        if (this.#moved)
            return true;
        this.#changed = Promise.withResolvers();
        try {
            await awaitWithContext(this.#changed.promise, this.#opening);
            return true;
        }
        catch {
            return false;
        }
        finally {
            this.#changed = undefined;
        }
    }
    /**
     * Computes its derives, the last of its own steps: one whose compute throws breaks the attempt; one over a followed
     * member nothing follows yet (its start `none`, ERNDL-1242) computes once that has a value.
     */
    #computeDerives() {
        for (const derive of this.#derives) {
            const start = derive.start();
            if (start.kind === "failed")
                return this.#broken(start.error);
        }
        return undefined;
    }
    /** Whether its version has followed members (ERNDL-1242). */
    #followsMembers() {
        return currentVersion(this.#object.served.contract).followed.size > 0;
    }
    /**
     * Its own steps before the natives in a version with followed members (ERNDL-1242): its own queries something follows
     * now load (a load its holders let go of meanwhile is not waited for; one still wanted that fails breaks the
     * attempt), the readers something follows now are waited for while something still does, then both are armed: from
     * then on each reads only while something follows it.
     */
    async #followedSteps(deadline) {
        for (const query of this.#queries) {
            if (query.live.followers === 0)
                continue;
            const loading = query.load(this.#opening);
            try {
                for (;;) {
                    const loaded = await this.#whileDemanded(loading, this.#demandWait());
                    if (loaded !== DROPPED)
                        break;
                    if (query.live.followers > 0)
                        continue;
                    // Let go of: a failure it still meets is reported (nobody awaits it to report it).
                    query.abandon(loading);
                    break;
                }
            }
            catch (error) {
                return this.#broken(error);
            }
        }
        for (const query of this.#queries)
            query.arm(this.#opening);
        if (this.#readers.length === 0)
            return undefined;
        const wanted = this.#wantedReaders();
        if (wanted.length > 0) {
            const reading = await this.#awaitReaders(wanted, "followed", deadline);
            if (reading !== undefined)
                return reading;
        }
        for (const reader of this.#readers)
            reader.arm(this.#opening);
        return undefined;
    }
    /**
     * The member check's walks (ERNDL-1242), each only where it can find something: the list rule when the attempt
     * declared a list or got a reference to a contract with followed members (decision 138: a plain member reaches
     * neither); with followed members of its own, what it follows for its life (`#followMembers`). The graph's nodes are
     * built once for both.
     */
    #checkMembers(state, followed) {
        const listRule = this.#extras?.listed !== undefined || getsFollowed(this.#references);
        if (!listRule && followed.size === 0)
            return;
        const nodes = attemptNodes(this.#readers);
        if (listRule)
            checkListRule(state, followed, nodes);
        if (followed.size > 0)
            this.#followMembers(followed, followedReads(state, followed, nodes));
    }
    /**
     * A version with followed members (ERNDL-1242): the object follows its plain state members for the attempt's life,
     * and every reader but the ones only followed members read (`followedReads`): what they read runs as long as the
     * object lives, as before followed members (a reader only a method reads too). A followed member is followed by its
     * holders, and by this attempt for as long as its object's holders demand it (`demand`).
     */
    #followMembers(followed, followedReach) {
        const follows = [];
        for (const { source } of this.#readers)
            if (!followedReach.has(source))
                follows.push(source);
        for (const { live } of this.#queries)
            if (!followedReach.has(live))
                follows.push(live);
        for (const [member, source] of this.#members.state) {
            if (source instanceof Source && !followed.has(member))
                follows.push(source);
        }
        for (const source of follows)
            source.follow();
        this.#more().lifeFollows = follows;
        const demand = this.#object.memberDemand;
        if (demand !== undefined)
            for (const member of demand.members)
                this.demand(member, true);
    }
    /**
     * Its object's holders demand followed member `member` now (`followed`), or no longer: it follows the member's
     * source meanwhile (a restart's successor opens what its holders read before they move to it). One that lets go
     * while it activates checks its readers again: one nothing follows any more is not waited for.
     */
    demand(member, followed) {
        const source = this.#members?.state.get(member);
        // Before its member check (it asks its object's demand there), or a member its version has plain or lacks.
        if (!(source instanceof Source) || !currentVersion(this.#object.served.contract).followed.has(member))
            return;
        const extras = this.#more();
        if (followed) {
            if (extras.demanded?.has(member) === true)
                return;
            extras.demanded ??= new Map();
            extras.demanded.set(member, source);
            source.follow();
        }
        else if (extras.demanded?.delete(member) === true) {
            source.unfollow();
            if (this.#isLive)
                return;
            this.dependencyMoved();
            const wait = extras.demandWait;
            if (wait === undefined)
                return;
            // Decided here, not when the drop reaches the wait's await a few microtasks later: a read resolving in between
            // would let a reader check open the next reader.
            wait.current = false;
            wait.dropped.resolve(DROPPED);
        }
    }
    /** At its end it lets go of what it followed (a document outlives the attempt). */
    #unfollowMembers() {
        const extras = this.#extras;
        // Only an attempt of a version with followed members follows anything.
        if (extras === undefined)
            return;
        const { lifeFollows, demanded } = extras;
        extras.lifeFollows = undefined;
        extras.demanded = undefined;
        if (lifeFollows !== undefined)
            for (const source of lifeFollows)
                source.unfollow();
        if (demanded !== undefined)
            for (const source of demanded.values())
                source.unfollow();
    }
    /**
     * Its readers something follows now (its plain members, through their derives), in declaration order; each follows
     * its arguments' source at once, so a reader declared before it that its arguments read is wanted too (asked last to
     * first). The others open when something follows them, after activation.
     */
    #wantedReaders() {
        const wanted = [];
        for (let at = this.#readers.length - 1; at >= 0; at--) {
            const reader = this.#readers[at];
            if (reader.wanted(this.#opening))
                wanted.push(reader);
        }
        return wanted.reverse();
    }
    /**
     * Opens `readers` (named queries something follows now; in `step` "followed", a version with followed members, at
     * each check those something still follows) and waits until each has a value (slice 14 §3.2), after its
     * derives are attached (the ones computing arguments are computed here) and before the others are computed (they
     * may read a live query). A reader that cannot read yet, or whose first run failed, parks the attempt on it
     * (`loading`, or `failed { waiting }`): its next adoption or a move of what it reads checks again. Arguments its
     * provider refuses and a builder that throws fail the attempt `broken`. Resolves `undefined` once all have values,
     * else with how the attempt ends.
     */
    async #awaitReaders(readers, step, deadline) {
        const label = `${this.#object.label}: a live query`;
        // Follows a reader this attempt is parked on: its next adoption (a good run heals it) checks again.
        const wake = { invalidate: () => this.dependencyMoved(), sourceRetired: () => { } };
        const open = step === "every"
            ? (long) => openReaders(readers, wake, long, label, this.#opening)
            : (long) => this.#openFollowedReaders(readers, wake, long, label);
        try {
            return await this.#park(NO_ITEMS, open, deadline);
        }
        finally {
            for (const reader of readers)
                reader.source.dependents.delete(wake);
        }
    }
    /**
     * One check of the readers something followed when its reader step began (a version with followed members): those
     * something still follows are opened; a read its holders let go of meanwhile is not waited for (the check ends, and
     * the next leaves that reader out).
     */
    async #openFollowedReaders(readers, wake, long, label) {
        // Last to first: a reader its holders let go of lets go of its arguments too, so an earlier reader that only
        // those arguments read is let go of in the same pass (a chain is released whole, never waited on).
        for (let at = readers.length - 1; at >= 0; at--) {
            const reader = readers[at];
            if (reader.source.followers === 0)
                reader.pause();
        }
        // Given up on at a drop, at once (`demand`): it then opens no further reader and installs no wake (the next check
        // decides who is still wanted).
        const wait = this.#demandWait();
        const opening = openReaders(readers.filter((reader) => reader.source.followers > 0), wake, long, label, this.#opening, () => wait.current);
        const opened = await this.#whileDemanded(opening, wait);
        return opened === DROPPED ? RECHECK : opened;
    }
    /** A wait its object's holders can end, from now until `#whileDemanded` over it settles. */
    #demandWait() {
        const wait = { dropped: Promise.withResolvers(), current: true };
        this.#more().demandWait = wait;
        return wait;
    }
    /**
     * `work` (a reader step's check, an own query's first load), until it settles or its object's holders let go of a
     * member this attempt follows for them (`demand` ends `wait`), whichever comes first: `DROPPED` then, `work` left to
     * settle into nothing (its own rejection observed here, never unhandled). A rejection of `work` before that throws.
     */
    async #whileDemanded(work, wait) {
        const settled = work.then((value) => ({ kind: "value", value }), (error) => ({ kind: "error", error }));
        try {
            const outcome = await Promise.race([settled, wait.dropped.promise]);
            if (outcome === DROPPED)
                return DROPPED;
            if (outcome.kind === "error")
                throw outcome.error;
            return outcome.value;
        }
        finally {
            this.#extras.demandWait = undefined;
        }
    }
    /**
     * A dependency of this parked attempt changed (its state, its cause, its first outcome): it checks again after the
     * batch that changed it, once however many changed. A change while it checks or loads pinned keys is remembered
     * (`#moved`); one outside parking costs a flag.
     */
    dependencyMoved() {
        if (this.#moved)
            return;
        this.#moved = true;
        if (this.#changed !== undefined)
            queueMicrotask(() => this.#changed?.resolve());
    }
    /** A registry it is parked on closed with its host: the parked attempt ends with `error`. */
    closed(error) {
        this.abandon({ kind: "ended", error });
    }
    /** Whether its factory pinned keys on its dependencies' keyed members (`at(key)`), which load while it is parked. */
    #pinsKeys() {
        for (const { binding } of this.#references)
            if (binding.pinsKeys)
                return true;
        return false;
    }
    /**
     * `ref.retry()` on its parked object (`failed { waiting }`): passed on to every failed dependency (a broken or
     * transient one retries, a parked one passes it on, a request waiting in an index is left alone), as a step of
     * `walk`; then it checks again (a key that failed to load is loaded again).
     */
    retryDependencies(walk) {
        for (const dependency of this.#parked ?? NO_ITEMS) {
            if (dependency.kind === "reference" && dependency.binding.refState.kind === "failed") {
                dependency.binding.retry(walk);
            }
        }
        this.dependencyMoved();
    }
    /**
     * The steps after the dependency check (its own: the member check, derives attached, the readers of named queries,
     * natives, followed sources, derives computed, the keys references pin on its keyed members), under the deadline.
     * A dependency that leaves `live` meanwhile changes nothing (R18 after live).
     */
    async #ownSteps(implementation, deadline) {
        let members;
        try {
            members = checkImplementation(this.#object.served.contract, implementation, this.#extras?.sourceOwner, this.#extras?.ordered ?? NO_ITEMS, this.#extras?.caches, this.granted);
            this.#members = members;
            if (this.#served.provider.replaces)
                this.#more().current = implementation;
            // Fed by their references from now on (the object's bindings tap them once it is live).
            for (const node of members.events.values())
                if (node instanceof ReexposedEvents)
                    node.attach();
            // Told to its holders as they come: an attempt not yet live leaves its readers' path not bound (they wait, D125),
            // and one that ended follows nothing (`#endFacade`).
            const facade = QueryFacade.of(members.queries, (change) => this.#object.queriesChanged(change));
            if (facade !== undefined)
                this.#more().facade = facade;
            const declarations = this.#extras?.registryDeclarations;
            if (declarations !== undefined)
                declarations.contributions = this.#resolveContributions(declarations);
            const { host, label } = this.#object;
            attachDerives(this.#derives, members.state, (member) => (error) => {
                // During activation a throwing derive fails the attempt, which `activation_failed` reports alone.
                if (!this.#isLive)
                    return;
                host.report({ kind: "derive_failed", object: label, ...(member === undefined ? {} : { member }), error });
            });
            this.#checkMembers(members.state, currentVersion(this.#object.served.contract).followed);
        }
        catch (error) {
            return this.#broken(error);
        }
        // Before the natives: an attempt that waits on a reader holds none (design §6), as one parked on a dependency.
        // Awaited only with readers something follows now: an attempt without any takes no extra turn before its natives.
        // With followed members (ERNDL-1242) its own steps of their own (`#followedSteps`); without, every reader reads
        // for the attempt's life, as before (this frame keeps no more than it did: no cost, D134).
        const reading = this.#followsMembers()
            ? await this.#followedSteps(deadline)
            : this.#readers.length > 0
                ? await this.#awaitReaders(this.#readers, "every", deadline)
                : undefined;
        if (reading !== undefined)
            return reading;
        for (const native of this.#natives) {
            // An attempt abandoned before this open (ended while it waited) closed its natives already: none opens late.
            if (this.#abandoned !== undefined)
                return this.#abandoned;
            try {
                await awaitWithContext(native.open(this.#opening), this.#opening);
            }
            catch (error) {
                return this.#abandoned ?? { kind: "failed", cause: openFailure(error, this.#object.label) };
            }
        }
        for (const follow of this.#follows) {
            if (this.#abandoned !== undefined)
                return this.#abandoned;
            try {
                await awaitWithContext(follow.attach(this.#opening), this.#opening);
            }
            catch (error) {
                const cause = { kind: "transient", error: asChordError(error, this.#object.label) };
                return this.#abandoned ?? { kind: "failed", cause };
            }
        }
        const failed = this.#computeDerives();
        if (failed !== undefined)
            return failed;
        return this.#abandoned ?? { kind: "live" };
    }
    /** Its declared contributions, as Chord follows them (its references are live now), by its plugin and type. */
    #resolveContributions({ declared }) {
        const { served, host } = this.#object;
        const contributor = { plugin: served.plugin, type: served.contract.name };
        return declared.map(({ registry, value }) => contributionOf(host.registryRecord(registry.name), contributor, registry.version, value));
    }
    /**
     * Brings the declared tables to their definitions before the references are bound (slice 6a §9): created fresh or
     * migrated eagerly, with the `readyTimeout` deadline paused meanwhile (resumed with the budget it had left).
     */
    async #prepareTables(declared, deadline) {
        const handles = [...declared.values()];
        const tables = handles.map(({ definition, sql }) => ({ definition, table: sql.table }));
        const fence = { admit: () => !this.#token.sealed && this.#abandoned === undefined, adopt: () => { } };
        const { store } = handles[0];
        // Every read over a table that is created or migrated now waits until it is ready (slice 14 §5): a migration's
        // chunks are not one commit, and a failed one leaves the table held.
        for (const { definition, sql } of handles) {
            const recorded = store.table(sql.table);
            if (recorded?.version !== definition.version || recorded.state !== "ready")
                store.reads.hold(sql.table);
        }
        deadline.pause();
        try {
            await prepareTables(tables, store, fence, this.#object.label, this.#opening);
        }
        finally {
            deadline.resume();
        }
        this.#bindSets(handles, store);
    }
    /**
     * The bindings of column sets follow this attempt's declarations (the committed code, slice 14 §5): each set a
     * table exposes is bound to it, a set its object bound before and no table exposes now is dropped; then the tables
     * are ready, and the reads over them compile again and run once. An attempt that declares no table drops what
     * its object had bound.
     */
    #bindSets(handles, store) {
        const object = this.#object;
        const { reads } = store;
        const exposed = new Set();
        for (const { definition, sql } of handles) {
            const set = definition.exposes?.name;
            if (set === undefined)
                continue;
            exposed.add(set);
            reads.bind(set, { table: sql.table, definition }, object);
        }
        for (const set of reads.boundBy(object))
            if (!exposed.has(set))
                reads.unbind(set, object);
        for (const { sql } of handles)
            reads.ready(sql.table);
    }
    /**
     * Runs the factory with declarations open; the member check establishes what it returned. A throwing factory
     * releases its pins.
     */
    #declare() {
        this.#declaring = true;
        try {
            const { served, params, principal } = this.#object;
            if (served.kind === "local")
                return served.factory(params, this);
            // A remote object's identity has its principal; an admitted one's factory gets what its admission allowed,
            // and its grantable members are built while declarations are open (slice 15 §1.3).
            const admitted = this.#admitted;
            if (admitted === undefined)
                return served.factory(params, principal, this);
            // An object's decision reads its value against its contract's grants: an `AdmittedValue`.
            const implementation = served.factory(params, principal, admitted.value, this);
            return grantedImplementation(served.contract, implementation, admitted.granted);
        }
        catch (error) {
            for (const release of this.#pins)
                release();
            throw error;
        }
        finally {
            this.#declaring = false;
        }
    }
    /**
     * Persisted data needs a stable identity (P3: a `local` type with empty params, also checked by the types) and the
     * host's store; returns the store.
     */
    #assertPersistable(what) {
        const { host, served, label } = this.#object;
        if (served.kind !== "local" || contractData(served.contract).params.fields.length > 0) {
            throw new Error(`${label}: ${what}: persist needs a stable identity (a local type with empty params)`);
        }
        if (host.store === undefined)
            throw new Error(`${label}: ${what}: persist needs a store`);
        return host.store;
    }
    /**
     * Adds `running` to `work` (its calls, routine calls or job invocations: the drain), with `cleanup` run once: when
     * it settles, or at teardown if it never does.
     */
    #admit(work, running, cleanup) {
        work.set(running, cleanup);
        // Out of the map already: the teardown ran the cleanup.
        const settled = () => {
            if (work.delete(running))
                cleanup?.();
        };
        running.then(settled, settled);
    }
    /** Whom this object's own work acts for: a remote object as its principal, a local one as the host; from this host. */
    #caller() {
        const { host, served, principal } = this.#object;
        return { principal: served.kind === "remote" ? principal : host.principal, incarnation: host.incarnation };
    }
    #broken(error) {
        const cause = { kind: "broken", error: asChordError(error, this.#object.label) };
        return this.#abandoned ?? { kind: "failed", cause };
    }
    /** Its extras, made by the first feature that needs one (all of them start undefined). */
    #more() {
        this.#extras ??= {
            adapted: undefined,
            routineRun: undefined,
            routines: undefined,
            jobs: undefined,
            tables: undefined,
            listed: undefined,
            runs: undefined,
            endedEarly: undefined,
            followWaitingFor: undefined,
            demandWait: undefined,
            lifeFollows: undefined,
            demanded: undefined,
            registryDeclarations: undefined,
            sourceOwner: undefined,
            sources: undefined,
            reloaded: undefined,
            facade: undefined,
            ordered: undefined,
            current: undefined,
            caches: undefined,
            commits: undefined,
        };
        return this.#extras;
    }
    #declarations() {
        const more = this.#more();
        more.registryDeclarations ??= {
            reads: [],
            retrySources: [],
            writables: [],
            declared: [],
            contributions: NO_ITEMS,
        };
        return more.registryDeclarations;
    }
    #assertDeclaring(declaration) {
        if (!this.#declaring) {
            throw new Error(`${this.#object.label}: self.${declaration} is valid only in the factory`);
        }
    }
}
/** Pins `key` on `slot` and loads it when it is not in memory; a failed load releases the pin. */
async function pinned(slot, key, context) {
    const release = slot.pin(key, context);
    try {
        await slot.ensure(key, context);
    }
    catch (error) {
        release();
        throw error;
    }
    return { source: slot.source(key), release };
}
//# sourceMappingURL=attempt.js.map