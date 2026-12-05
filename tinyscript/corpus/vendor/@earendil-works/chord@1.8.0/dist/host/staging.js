// Staging (slice 7b §2; per plugin, decision "Per plugin at startup and reload"): each plugin's setup runs into a table of
// its own (the types it serves with their providers, the registries it serves, its facet contributions) with `load`'s
// checks, merged into the staged table beside the live one, where a type or registry another plugin serves already
// fails the plugin; and an object's new factory run against a recording `self`, which keeps what the factory declares
// (documents, tables, jobs, contributions, requests with their contract versions) and activates, binds and opens
// nothing, so a reload decides which plugins keep their old code before its commit, and a restart knows the requests
// its successor will make (its readiness).
// `load` stages its facets the same way and publishes them.
import { contractData, currentVersion, fingerprintOf, ticksNormal } from "../contracts/internal.js";
import { bindProvider, checkParams } from "../data/internal.js";
import { NO_ITEMS } from "../lists.js";
import { checkProvider } from "../registries/internal.js";
import { CommitFeed } from "../store/cache-commit.js";
import { checkExposedOnce } from "../store/column-set.js";
import { checkLiveQuery } from "../store/live-query.js";
import { tableSqlName } from "../store/sql.js";
import { refuseAdmittedJob } from "./admission.js";
import { checkCached } from "./cached-member.js";
import { AttemptCaches } from "./cached-table.js";
import { setUp } from "./facet.js";
import { followedOver } from "./follow-over.js";
import { checkListRule, followedMemberNode, listNode } from "./member-reads.js";
import { grantedImplementation, notOwnOrdered, reexposedOrdered } from "./members.js";
import { notWritable } from "./ordered-source.js";
import { firstOf, listName, namedBuilders, namedQueryExpected, oneSource, ownOrderedRefused, pagesOf, tableExpected, undeclaredTable, } from "./read-declarations.js";
import { retrySource } from "./retry-on.js";
/** An npm package name, scoped or not. */
const PLUGIN_NAME = /^(?:@[a-z0-9~-][a-z0-9._~-]*\/)?[a-z0-9~-][a-z0-9._~-]*$/;
/** Whether `name` is a valid plugin name: an npm package name, scoped or not (the plugins component checks it too). */
export function isPluginName(name) {
    return PLUGIN_NAME.test(name);
}
/**
 * Throws for the first plugin of `facets` whose name is no npm package name: a programming error, so `load` and
 * `reload` throw before they change anything (decision "Mistakes that wait are reported at once" (d)).
 */
export function checkPluginNames(facets) {
    for (const { name } of facets)
        if (!isPluginName(name))
            throw new Error(`"${name}" is not a valid plugin name`);
}
/** A staged table with nothing in it. */
export function emptyStaged() {
    return { types: new Map(), registries: new Map(), plugins: new Map() };
}
/**
 * Runs one plugin's setup (its name checked by `checkPluginNames` before) and checks what it declared: a type or
 * registry it serves twice, a remote type on a host without a principal or address, every provider's `accepts`
 * (`checkAccepts`) and every registry provider's shape. Throws the first error, naming the plugin.
 */
export function stagePlugin({ name, facet }, host) {
    // The host's presence lists are typed for its `P`.
    const references = host.references;
    const types = new Map();
    const registries = new Map();
    try {
        const { served, contributions } = setUp(name, facet, { references, principalKey: host.principalKey });
        for (const entry of served)
            stageEntry(name, entry, types, registries, host);
        return { name, types, registries, contributions };
    }
    catch (error) {
        throw named(error, `plugin "${name}"`);
    }
}
/**
 * Merges `plugin` into `staged`; a type or registry another plugin serves there already refuses it (its error
 * returned, nothing merged).
 */
export function addStaged(staged, plugin) {
    for (const name of plugin.types.keys()) {
        const other = staged.types.get(name);
        if (other !== undefined)
            return new Error(`plugin "${plugin.name}": ${name} is served twice (plugin "${other.plugin}")`);
    }
    for (const name of plugin.registries.keys()) {
        const other = staged.registries.get(name);
        if (other !== undefined) {
            return new Error(`plugin "${plugin.name}": registry ${name} is served twice (plugin "${other.plugin}")`);
        }
    }
    for (const [name, served] of plugin.types)
        staged.types.set(name, served);
    for (const [name, registry] of plugin.registries)
        staged.registries.set(name, registry);
    staged.plugins.set(plugin.name, plugin);
    return undefined;
}
/** Stages one served entry of `plugin` into its tables: a registry's provider, or a type as `Served`. */
function stageEntry(plugin, entry, types, registries, host) {
    if (entry.kind === "registry") {
        const { registry, provider } = entry;
        if (registries.has(registry.name))
            throw new Error(`registry ${registry.name} is served twice`);
        checkProvider(registry.name, provider);
        registries.set(registry.name, { plugin, registry, provider });
        return;
    }
    const { contract, factory, options } = entry;
    if (types.has(contract.name))
        throw new Error(`${contract.name} is served twice`);
    // A client serves only local types (§3): a remote object is owned by a principal of the host serving it.
    if (contract.kind === "remote" && host.principal === undefined) {
        throw new Error(`${contract.name}: a host without a principal serves only local types`);
    }
    // A remote object lives on the host its `hostAddress` names: only a host with an address can be that host.
    if (contract.kind === "remote" && host.address === undefined) {
        throw new Error(`${contract.name}: a host without an address serves only local types`);
    }
    const provider = bindProvider(contract, options.accepts ?? {});
    const common = { plugin, provider, linger: options.linger ?? 0, traced: options.untraced !== true };
    const admission = servedAdmission(contract, options.admit);
    // The contract's kind decides the factory's signature and the contract's shape.
    const served = contract.kind === "local"
        ? {
            ...common,
            kind: "local",
            contract: contract,
            factory: factory,
            hostLifetime: contractData(contract).params.fields.length === 0,
        }
        : {
            ...common,
            kind: "remote",
            contract: contract,
            factory: factory,
            admission,
        };
    types.set(contract.name, served);
}
/**
 * A served type's admission (slice 14 §2.1, D149; declaration policy): a remote contract that declares an `admission`
 * or any tick is served with `admit`, and only such a contract is; anything else refuses the plugin. Its fingerprint
 * covers the admission's schema and the ticks with what they give (what an admitted value expands to): what staging
 * compares.
 */
function servedAdmission(contract, admit) {
    const declared = contractData(contract).admission;
    const { ticks } = currentVersion(contract);
    const takes = declared !== undefined || ticks.length > 0;
    if (!takes && admit === undefined)
        return undefined;
    const { name } = contract;
    if (contract.kind === "local")
        throw new Error(`${name}: only a remote type takes an admission (admit)`);
    if (!takes)
        throw new Error(`${name}: admit needs an admission or ticks in the contract`);
    if (typeof admit !== "function") {
        throw new Error(`${name}: its contract takes an admission (its admission or ticks): serve it with admit`);
    }
    const fingerprint = fingerprintOf({ admission: declared?.fingerprint ?? null, ticks: ticksNormal(ticks) });
    // Plugin code: what it returns is checked when an attempt runs it.
    return { admit: admit, fingerprint };
}
/**
 * Runs `served`'s factory for `object` (its params and principal) against a recording `self` and returns what it
 * declared. Every declaration check an attempt makes runs, without effects (declared twice; persisted data in a type
 * without a stable identity, on a host without a store, or claimed by another owner; contributions outside
 * host-lifetime objects, or twice; `retryOn` sources that do not outlive the attempt; params; a document or job
 * declared at an older version than the object's, or at its version with another schema); a throw is the factory's.
 * Handles it hands out are inert, except registry values (the host's own, which `retryOn` checks by kind).
 *
 * An admitted type (slice 14 §2.5): its new `admit` runs first, against what an admission declares with; its new
 * factory is rehearsed with the object's current admitted value only when that value was decided under an admission
 * schema of the new one's fingerprint. Otherwise (another fingerprint; an object denied, parked or failed) the factory
 * is not rehearsed, a limit accepted: its declaration errors appear at its activation, and its requests are not
 * recorded.
 */
export function recordFactory(object, served, context) {
    const recording = new RecordingSelf(object, served, context);
    // A recording `self` takes every declaration a factory makes, its handles inert.
    const self = recording;
    try {
        if (served.kind === "local") {
            recording.checkReturned(served.factory(object.params, self));
        }
        else if (served.admission === undefined) {
            // A remote object's identity has its principal.
            recording.checkReturned(served.factory(object.params, object.principal, self));
        }
        else {
            const { admit, fingerprint } = served.admission;
            admit(object.params, object.principal, recording.admitSelf());
            const admitted = object.admitted;
            if (admitted?.fingerprint === fingerprint) {
                const { value, granted } = admitted.allowed;
                // An object's decision reads its value against its contract's grants: an `AdmittedValue`.
                const implementation = served.factory(object.params, object.principal, value, self);
                recording.checkReturned(grantedImplementation(served.contract, implementation, granted));
            }
        }
    }
    catch (error) {
        throw named(error, `plugin "${served.plugin}", ${object.label}`);
    }
    finally {
        recording.declaring = false;
    }
    return recording.recorded;
}
/** A staging error naming where it happened (`what`): its message prefixed, the error itself its cause. */
function named(error, what) {
    const message = error instanceof Error ? error.message : String(error);
    return new Error(`${what}: ${message}`, { cause: error });
}
/**
 * The value of the handles a recording `self` hands out: any property or call gives `inside(handle)` (the handle
 * itself by default), a property `named` has gives its own handle, and it is never a thenable. Typed `never` (a cast: it stands for every handle type, and
 * nothing reads it as one).
 */
function inert(inside = (handle) => handle, named) {
    const handle = new Proxy(() => { }, {
        get: (_target, property) => {
            if (property === "then")
                return undefined;
            return (typeof property === "string" ? named?.get(property) : undefined) ?? inside(handle);
        },
        apply: () => inside(handle),
    });
    return handle;
}
/** Any handle whose kind staging does not follow: a reference and everything reached through one, a derive. */
const INERT = inert();
/** What `self.queries` returns and each named query of it: what readers take, and `self.query` does not. */
const INERT_NAMED = inert();
/** A reference's ordered member: what a list takes (ERNDL-1317). */
const INERT_ORDERED = inert();
/** A writable's handle: one source `self.follow(over, attach)` takes, as the registry values staging has. */
const INERT_WRITABLE = inert(() => INERT);
/** A factory's `self` during staging: it records declarations and checks them; it activates nothing. */
class RecordingSelf {
    declaring = true;
    #object;
    #served;
    #context;
    #documents = new Map();
    #tables = new Map();
    /**
     * Its declared tables' handles, each its own (what `self.query`, `self.queries` and `self.cache` take, and no reader
     * does), with the definition it stands for.
     */
    #tableHandles = new Map();
    /** Its caches (`self.cache`), their specs checked as an attempt checks them; never loaded. Made by the first. */
    #caches;
    #jobs = new Map();
    #contributions = new Map();
    #requests = [];
    #listed = new Set();
    /** What its derive, reader and list handles read, for the list rule (`member-reads.ts`); gone with the staging. */
    #graph = new Map();
    /**
     * What its `self.ordered` returns: an ordered member's implementation, made at its first call, one per recording so
     * that staging tells this factory's own from another's as the member check does; a list refuses it (D232 6c), and
     * another recording's falls to `oneSource`'s refusal (the activation refuses any `self.ordered` source).
     */
    #ownOrdered;
    constructor(object, served, context) {
        this.#object = object;
        this.#served = served;
        this.#context = context;
    }
    /** What a recorded `admit` declares with: references, registries, derives and live queries, recorded as its own. */
    admitSelf() {
        // A recording `self` takes these declarations; its handles are inert.
        return {
            get: (Type, params) => this.get(Type, params),
            registry: (R) => this.registry(R),
            derive: (sources) => this.derive(sources),
            liveQuery: (query, args, range) => this.liveQuery(query, args, range),
        };
    }
    /**
     * What staging checks of what the factory returned (`implementation`, a remote one's as its grants exposed it), as the
     * activation's member check would: the list rule (a plain state member that reaches a recorded list or a reference's
     * followed member throws), and an ordered member that is not this factory's own `self.ordered` (a reference's
     * re-exposed: D232 6a).
     */
    checkReturned(implementation) {
        const { members, followed } = currentVersion(this.#served.contract);
        // Plugin code: the attempt's member check establishes the shape; a missing member is that check's to refuse.
        const fields = implementation;
        const state = [...members.state.keys()].map((member) => [member, fields?.[member]]);
        checkListRule(state, followed, (node) => this.#graph.get(node));
        for (const member of members.ordered.keys()) {
            const value = fields?.[member];
            if (value === INERT_ORDERED)
                throw reexposedOrdered(member);
            if (this.#ownOrdered === undefined || value !== this.#ownOrdered)
                throw notOwnOrdered(member);
        }
        if (members.cached.size > 0)
            checkCached(members.cached, (member) => fields?.[member], this.#caches);
    }
    get recorded() {
        return {
            documents: [...this.#documents.values()],
            tables: [...this.#tables.values()],
            jobs: [...this.#jobs.values()],
            contributions: [...this.#contributions.values()],
            requests: this.#requests,
        };
    }
    document(definition) {
        this.#assertDeclaring("document");
        const what = `document "${definition.name}"`;
        if (this.#documents.has(definition.name))
            throw new Error(`${this.#object.label}: ${what} is declared twice`);
        if (definition.persist)
            this.#assertClaimable(what, ["chord"]);
        this.#object.documents.check(definition);
        this.#documents.set(definition.name, definition);
        return INERT;
    }
    table(definition) {
        this.#assertDeclaring("table");
        const store = this.#assertPersistable(`table "${definition.name}"`);
        if (this.#tables.has(definition.name)) {
            throw new Error(`${this.#object.label}: table "${definition.name}" is declared twice`);
        }
        const object = this.#object;
        store.claims.assertTable(tableSqlName(object.served.contract.name, definition.name), object);
        checkExposedOnce(definition, this.#tables.values(), object.label);
        this.#tables.set(definition.name, definition);
        const handle = inert(() => INERT);
        this.#tableHandles.set(handle, definition);
        return handle;
    }
    /** A live query over a table this factory declared (the query names which), limited. */
    query(table, q, limit) {
        this.#assertDeclaring("query");
        const label = this.#object.label;
        if (table === INERT_NAMED)
            throw tableExpected(label);
        const declared = this.#tableHandles.get(table);
        if (declared === undefined || declared !== q.table)
            throw undeclaredTable(label, "query");
        checkLiveQuery(declared, q, limit, label);
        return INERT;
    }
    /**
     * Named queries, their readers and lists: the checks an attempt makes on its declarations
     * (`read-declarations.ts`), then inert handles. A recorded handle says what it stands for (a table, a named query
     * of this object, anything else), so a table given to a reader and a named query given to `self.query` are
     * refused here as an attempt refuses them. What a reference's member is, is known only when it is bound: a
     * reader given a member that is no named query fails at activation. Staging has no effects: nothing is compiled,
     * read or bound, and no list's end is touched.
     */
    queries(table, _options, builders) {
        this.#assertDeclaring("queries");
        const { label } = this.#object;
        if (!this.#tableHandles.has(table))
            throw undeclaredTable(label, "queries");
        namedBuilders(label, builders);
        return INERT_NAMED;
    }
    /** A cache of a table this factory declared: its spec checked against the table as an attempt checks it. */
    cache(table, spec) {
        this.#assertDeclaring("cache");
        const { label, served } = this.#object;
        const definition = this.#tableHandles.get(table);
        if (definition === undefined)
            throw undeclaredTable(label, "cache");
        const store = this.#assertPersistable(`cache of "${definition.name}"`);
        // Never loaded: its caches adopt no commit, so their commit feed tells nothing.
        this.#caches ??= new AttemptCaches(store, new CommitFeed());
        const sqlName = tableSqlName(served.contract.name, definition.name);
        // Plugin code: the spec is checked as declaration input.
        return this.#caches.declare(definition, sqlName, spec, label);
    }
    /** A commit listener: inert, as the staging's caches are (nothing it stages adopts a commit). */
    subscribeCommit(_listener) {
        this.#assertDeclaring("subscribeCommit");
    }
    liveQuery(query, args, range) {
        this.#assertDeclaring("liveQuery");
        const { label } = this.#object;
        firstOf(label, range);
        this.#checkNamed(query, "liveQuery");
        return this.#recorded({ kind: "reads", sources: [args] });
    }
    count(query, args) {
        this.#assertDeclaring("count");
        this.#checkNamed(query, "count");
        return this.#recorded({ kind: "reads", sources: [args] });
    }
    list(name, sources, options) {
        this.#assertDeclaring("list");
        const { label } = this.#object;
        const pages = pagesOf(label, options);
        if (this.#ownOrdered !== undefined && sources === this.#ownOrdered)
            throw ownOrderedRefused(label);
        const query = sources === INERT_ORDERED ? undefined : oneSource(label, sources)[0];
        const listed = listName(label, name, this.#listed);
        if (query !== undefined)
            this.#checkNamed(query, `list "${listed}"`);
        const value = this.#recorded(listNode(listed, NO_ITEMS));
        // The attempt's handle as it is, a whole list's `{ value }` or a paged one's `{ value, more }`: spread or read,
        // its `value` stays the recorded list (`more` runs only in a method, never in staging).
        return (pages.kind === "whole" ? { value } : { value, more: INERT });
    }
    /** A fresh inert handle that the list rule knows as `node`. */
    #recorded(node) {
        const handle = inert();
        this.#graph.set(handle, node);
        return handle;
    }
    /** Refuses what a reader was given when it cannot be a named query: a table, or no handle of this `self`. */
    #checkNamed(query, declaration) {
        if (query !== INERT_NAMED && query !== INERT)
            throw namedQueryExpected(this.#object.label, declaration);
    }
    derive(sources) {
        this.#assertDeclaring("derive");
        // Plugin code: a derive's sources are a list (the attempt refuses anything else when it attaches).
        return this.#recorded({ kind: "reads", sources: Array.isArray(sources) ? sources : [] });
    }
    get(Type, params) {
        this.#assertDeclaring("get");
        const checked = checkParams(Type, params, this.#context);
        this.#requests.push({ kind: "type", contract: Type, params: checked.params });
        const { followed, members: declared } = currentVersion(Type);
        if (followed.size === 0 && declared.ordered.size === 0)
            return INERT;
        // Its followed members are followed members to the list rule (decision 138), its ordered members what a list
        // takes; anything else of it is inert.
        const members = new Map();
        for (const member of followed)
            members.set(member, this.#recorded(followedMemberNode(member, Type.name)));
        for (const member of declared.ordered.keys())
            members.set(member, INERT_ORDERED);
        return inert((handle) => handle, members);
    }
    registry(R) {
        this.#assertDeclaring("registry");
        this.#requests.push({ kind: "registry", registry: R });
        // The host's own value (an attempt declares the same one): `retryOn` checks its kind.
        return this.#object.host.registryRecord(R.name).value(R.version);
    }
    writable() {
        this.#assertDeclaring("writable");
        return INERT_WRITABLE;
    }
    events() {
        this.#assertDeclaring("events");
        return INERT;
    }
    ordered(first, second) {
        this.#assertDeclaring("ordered");
        // Over an input (an attach after it): a writable, here staging's own; anything else is refused.
        if (typeof second === "function" && first !== INERT_WRITABLE)
            throw notWritable(this.#object.label);
        this.#ownOrdered ??= inert();
        // Its handle, typed as every recording handle is (`inert`).
        return this.#ownOrdered;
    }
    retryOn(...sources) {
        this.#assertDeclaring("retryOn");
        for (const source of sources)
            retrySource(source, this.#object.label);
    }
    contribute(R) {
        this.#assertDeclaring("contribute");
        const served = this.#served;
        const { label } = this.#object;
        // R21: plugin code is bundled without type checks.
        if (served.kind !== "local" || !served.hostLifetime) {
            throw new Error(`${label}: self.contribute is valid only in a local type with empty params`);
        }
        if (this.#contributions.has(R.name))
            throw new Error(`${label}: registry ${R.name} is contributed to twice`);
        this.#contributions.set(R.name, R);
    }
    open() {
        this.#assertDeclaring("open");
        return INERT;
    }
    tx() {
        throw new Error(`${this.#object.label}: self.tx runs in calls, not in a factory`);
    }
    follow(first, attach) {
        this.#assertDeclaring("follow");
        // Over a changing source: a registry value (the host's own) or a writable; anything else is refused.
        if (attach !== undefined && first !== INERT_WRITABLE)
            followedOver(first, this.#object.label);
        return INERT;
    }
    on() {
        this.#assertDeclaring("on");
    }
    onLive() {
        this.#assertDeclaring("onLive");
    }
    job(definition) {
        this.#assertDeclaring("job");
        const object = this.#object;
        refuseAdmittedJob(this.#served, object.label);
        if (this.#jobs.has(definition.name))
            throw new Error(`${object.label}: job "${definition.name}" is declared twice`);
        if (definition.persist !== undefined) {
            this.#assertClaimable(`job "${definition.name}"`, ["chord.jobs", "chord.job-states"]);
        }
        object.checkJob(definition);
        this.#jobs.set(definition.name, definition);
        return INERT;
    }
    /** Persisted data needs a stable identity (P3) and the host's store, as an attempt checks; returns the store. */
    #assertPersistable(what) {
        const served = this.#served;
        const { host, label } = this.#object;
        if (served.kind !== "local" || contractData(served.contract).params.fields.length > 0) {
            throw new Error(`${label}: ${what}: persist needs a stable identity (a local type with empty params)`);
        }
        if (host.store === undefined)
            throw new Error(`${label}: ${what}: persist needs a store`);
        return host.store;
    }
    /** Persisted documents in `namespaces`: as `#assertPersistable`, and not claimed by another owner. */
    #assertClaimable(what, namespaces) {
        const store = this.#assertPersistable(what);
        const object = this.#object;
        for (const namespace of namespaces)
            store.claims.assertDocuments(object.served.contract.name, namespace, object);
    }
    #assertDeclaring(declaration) {
        if (!this.declaring)
            throw new Error(`${this.#object.label}: self.${declaration} is valid only in the factory`);
    }
}
//# sourceMappingURL=staging.js.map