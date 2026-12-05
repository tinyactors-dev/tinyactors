// Named queries (slice 14 §3.1): what `self.queries(table, options, builders)` returns, one `OwnQuery` per name, and
// what a reference shows for a `queries` member, one `ReferenceQuery` per name, each made by its first use (slice 15
// §5). A reader (`self.liveQuery`, `self.count`, `self.list`, `page`) asks either for the provider's declaration,
// checks its arguments, builds the query and reads it through the store. A facade implements its `queries` member
// with a reference's (decision "A facade re-exposes a reference's named queries"): its readers get the owner's
// declaration through it.
import { canonicalJsonOnly, check, validatorFor } from "../data/internal.js";
import { partnerName } from "../store/expression.js";
import { readPage } from "../store/page.js";
import { Query } from "../store/query.js";
import { ReadPlan } from "../store/read-plan.js";
import { decodeScalar, versionColumn } from "../store/rows.js";
import { SharedReads } from "../store/shared-read.js";
/** A named query as readers hold it: its owner's declaration, or a reference's member. */
export class NamedQueryHandle {
    /** The provider's declaration; throws while the provider is not live (a reference's state says why). */
    provided() {
        const resolved = this.resolve();
        if (resolved.kind === "query")
            return resolved.query;
        throw resolved.error;
    }
    /** Up to `limit` items for `args` (after `options.after`), and the cursor of the next page when there is one. */
    page(args, limit, context, options = {}) {
        return this.provided().pageOf(args, limit, context, options.after);
    }
}
/**
 * A named query as its owner declared it: the table, the builder, the schema its arguments are checked by (the
 * contract's when the query is listed there, its own otherwise), the columns its mapping gets and the mapping.
 */
export class OwnQuery extends NamedQueryHandle {
    label;
    handle;
    #builder;
    #projection;
    #map;
    /** Its own resolution, made once: it is the declaration. */
    #resolved = { kind: "query", query: this };
    /** Where its live reads share their plans' shape (a page, read once, takes none). */
    #shapes = { last: undefined };
    /** Its open shared reads by shape and arguments: they go with it (with the provider's attempt). */
    #shared = new SharedReads();
    /** The schema of its arguments: its own (a private query), or the contract's once its member was checked. */
    #args;
    #listed = false;
    #owner;
    #name;
    constructor(owner, name, handle, builder, options, args) {
        super();
        this.label = `${owner}: query "${name}"`;
        this.#owner = owner;
        this.#name = name;
        this.handle = handle;
        this.#builder = builder;
        this.#projection = {
            ...(options.reads === undefined ? {} : { reads: options.reads }),
            ...(options.partnerReads === undefined ? {} : { partnerReads: options.partnerReads }),
        };
        this.#map = options.map;
        this.#args = args;
    }
    /** Read by its own object: that object and its name (no member: no reference's path). */
    identity() {
        return { provider: this.#owner, member: undefined, name: this.#name };
    }
    /** Whether its arguments have a schema: its own, or the contract's. */
    get checked() {
        return this.#args !== undefined;
    }
    resolve() {
        return this.#resolved;
    }
    /** Its object's own declaration moves with the reading attempt: nothing to tell. */
    follow() { }
    unfollow() { }
    concerns() {
        return false;
    }
    /**
     * The contract lists this query with the argument schema `args` (the member check): a listed query brings no
     * schema of its own (declaration policy).
     */
    listed(args) {
        if (this.#listed)
            return;
        if (this.#args !== undefined)
            throw new Error(`${this.label}: the contract has its argument schema; give only the builder`);
        this.#args = args;
        this.#listed = true;
    }
    /**
     * What reading this query for `args` reads: `args` checked (a trust boundary), the query built and checked, shared
     * with the other readers of these arguments by their canonical JSON.
     */
    target(args, context) {
        const query = this.#build(args, context);
        // A schema without a type checks nothing: what is no JSON is refused here, in the walk that makes the key.
        const key = canonicalJsonOnly(args, context);
        return new OwnTarget(this, query, this.#projection, this.#shapes, this.#shared, key);
    }
    /** One page, read once: not live. */
    async pageOf(args, limit, context, after) {
        const { handle } = this;
        handle.owner.assertLive();
        const query = this.#build(args, context);
        const plan = new ReadPlan(query, handle.sql.table, this.#projection, "rows", handle.store.reads);
        const page = await readPage(handle.store, plan, limit, after, context);
        const items = page.stored.map((row) => this.decodeRow(query, row, context));
        return page.next === undefined ? { items } : { items, next: page.next };
    }
    #build(args, context) {
        const schema = this.#args;
        // Declaration policy: a query the contract does not list brings its schema (`name: [argsSchema, builder]`).
        if (schema === undefined)
            throw new Error(`${this.label}: a private query brings its argument schema`);
        check(validatorFor(schema, context), args, "args", context);
        // The builder is plugin code: what it returns is checked.
        const built = this.#builder(args);
        if (!(built instanceof Query) || built.table !== this.handle.definition) {
            throw new Error(`${this.label}: the builder returns a query of table "${this.handle.definition.name}"`);
        }
        return built;
    }
    /**
     * A stored row as readers get it: the row (and partner) decoded and mapped. The statement also selects what the
     * store needs (the key, the order and match columns): the mapping gets only the columns `reads` and
     * `partnerReads` list, so a column it does not declare is absent, at once and visibly.
     */
    decodeRow(query, stored, context) {
        const { reads, partnerReads } = this.#projection;
        const { definition } = this.handle;
        const own = reads === undefined ? stored : projected(stored, reads);
        const row = definition.rows.decode(own, context);
        const joined = query.joined;
        const map = this.#map;
        // A table's rows hold its columns' values (scalars and JSON); a mapping's result is the item (its contract's).
        if (map === undefined)
            return row;
        return map(row, joined === undefined ? NO_PARTNER : partnerRow(joined.set, partnerReads, stored));
    }
}
/**
 * What a live read of a named query reads: the query built for its arguments, kept open as its own spec and shared
 * as its own sharing, decoding by its declaration. A class: a spec object and a decoding closure cost 208 B per read,
 * this 72 B.
 */
class OwnTarget {
    query;
    table;
    projection;
    owner;
    shapes;
    shared;
    args;
    #own;
    constructor(own, query, projection, shapes, shared, args) {
        this.#own = own;
        this.query = query;
        this.table = own.handle.sql.table;
        this.projection = projection;
        this.owner = own.handle;
        this.shapes = shapes;
        this.shared = shared;
        this.args = args;
    }
    /** It is its own spec. */
    get spec() {
        return this;
    }
    /** It is its own sharing. */
    get sharing() {
        return this;
    }
    decode(stored, context) {
        return this.#own.decodeRow(this.query, stored, context);
    }
}
const NO_PARTNER = {};
/** The columns `names` of `stored`, each `json(...)` one with its version column. */
function projected(stored, names) {
    const row = {};
    for (const name of names) {
        row[name] = stored[name];
        const version = stored[versionColumn(name)];
        if (version !== undefined)
            row[versionColumn(name)] = version;
    }
    return row;
}
/** The joined set's columns `names` (all without) of `stored` (named `<set>:<column>` there), decoded. */
function partnerRow(set, names, stored) {
    const row = {};
    for (const name of names ?? set.byName.keys()) {
        const value = stored[partnerName(set.name, name)];
        // A set's columns are scalar (`defineColumns` refuses `json(...)`).
        if (value !== null && value !== undefined)
            row[name] = decodeScalar(set.byName.get(name), value);
    }
    return row;
}
/**
 * A reference's `queries` member (slice 15 §5): its named queries, each made by its first use and kept as an own
 * property. A store offers many and a reader reads few, so a reference made pays for none it does not read.
 */
export function referenceQueries(binding, member, queries) {
    let Queries = QUERIES_CLASSES.get(queries);
    if (Queries === undefined) {
        Queries = class extends ReferenceQueries {
        };
        for (const name of queries.args.keys()) {
            const get = function () {
                return ReferenceQueries.make(this, name);
            };
            Object.defineProperty(Queries.prototype, name, { get, enumerable: true });
        }
        QUERIES_CLASSES.set(queries, Queries);
    }
    return new Queries(binding, member);
}
/**
 * The class of a `queries` member's object per member of a contract version (its `QueriesData`): a getter per name
 * on its prototype. Weak: a contract nobody holds takes its classes along.
 */
const QUERIES_CLASSES = new WeakMap();
/** What a `queries` member's object knows: the reference and the member; its names are its class's getters. */
class ReferenceQueries {
    #binding;
    #member;
    constructor(binding, member) {
        this.#binding = binding;
        this.#member = member;
    }
    /** The reference and the member `queries` shows, re-exposed by a facade (a static, as `make`). */
    static source(queries) {
        return { kind: "reexposed", binding: queries.#binding, member: queries.#member };
    }
    /** The query `name` of `queries`, made now and kept as its own property (a static: no name of a query shadows it). */
    static make(queries, name) {
        const query = new ReferenceQuery(queries.#binding, queries.#member, name);
        Object.defineProperty(queries, name, { value: query, enumerable: true });
        return query;
    }
}
/** A named query of a reference's `queries` member: the provider's declaration of that name, while it is live. */
export class ReferenceQuery extends NamedQueryHandle {
    #binding;
    #member;
    #name;
    constructor(binding, member, name) {
        super();
        this.#binding = binding;
        this.#member = member;
        this.#name = name;
    }
    /** Built when asked: only error paths and reports read it (slice 15 §5). */
    get label() {
        return `${this.#binding.label}: query "${this.#member}.${this.#name}"`;
    }
    /** Its provider (the reference's object), the member and its name. */
    identity() {
        return { provider: this.#binding.label, member: this.#member, name: this.#name };
    }
    resolve() {
        return this.#binding.resolveQuery(this.#member, this.#name);
    }
    follow(follower) {
        this.#binding.followQueries(follower);
    }
    unfollow(follower) {
        this.#binding.unfollowQueries(follower);
    }
    /** Another instance of its object, or a change of its member. */
    concerns(change) {
        return change.kind === "instance" || change.members.has(this.#member);
    }
}
/** What `value` implements a `queries` member with (`QueriesImplementation`); `undefined` for anything else. */
export function resolveQueries(value) {
    if (value instanceof ReferenceQueries)
        return ReferenceQueries.source(value);
    // One named query (`store.persons.ofIds`) is no member: a facade re-exposes the whole member (its contract lists which).
    if (typeof value !== "object" || value === null || value instanceof NamedQueryHandle)
        return undefined;
    const entries = Object.entries(value);
    if (!entries.every(([, each]) => each instanceof OwnQuery))
        return undefined;
    return { kind: "own", queries: new Map(entries) };
}
//# sourceMappingURL=named-query.js.map