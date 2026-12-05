// `evolveTable(previous, (t) => t…)` (slice 6a §9; decision "Second spec review: the majority"): the next version of a
// table from the edits of one migration. The editor's types order the edits (`rename`, `add` and `json` before the
// data step, `drop`, `index` and `dropIndex` after it) and track the columns and key through the chain; at runtime one
// editor records the edits, checks each as it is made, and materializes the new version at the end.
import { opt } from "../contracts/index.js";
import { editWith } from "../contracts/internal.js";
import { isOptional } from "../contracts/schema.js";
import { checkColumnName, columnRecord, describeColumns, } from "./columns.js";
import { compileSet, compileWhere } from "./expression.js";
import { INDEX_NAME, indexColumns, TableDefinition } from "./table.js";
/**
 * Appends the next version (`previous.version + 1`) with the edits `edit` makes; `edit` must return the editor it was
 * given. Every version is materialized and fingerprinted here; the object serves the newest, and its activation
 * migrates a store at an older version through each one.
 */
export function evolveTable(previous, edit, options = {}) {
    // The runtime editor works on untyped definitions; the types live in the editor interfaces.
    const editor = new Editor(previous, options);
    // The editor interfaces track the edits in the types; at runtime every edit returns the same editor.
    editWith(editor, edit, `${previous.name}: evolveTable`);
    return editor.finish();
}
/**
 * The editor at runtime: the columns, key and indexes as the edits leave them, the edits before and after the data
 * step, and the step. Each edit is checked as it is made (declaration policy: JavaScript callers reach the checks).
 */
class Editor {
    #previous;
    #what;
    #schemas;
    #key;
    #indexes;
    /** `before` until the data step or the first `drop`, `index` or `dropIndex`. */
    #phase = "before";
    #before = [];
    #step;
    #after = [];
    /** The set the finished version exposes; the versions a data step reads expose none. */
    #exposes;
    constructor(previous, options) {
        this.#previous = previous;
        this.#exposes = options.exposes === "none" ? undefined : (options.exposes ?? previous.exposes);
        this.#what = `${previous.name} version ${previous.version + 1}`;
        this.#schemas = { ...previous.schemas };
        this.#key = [...previous.key];
        this.#indexes = new Map(previous.indexes);
    }
    rename(from, to) {
        this.#assertBefore("rename");
        this.#assertColumn(from, "rename");
        // Checked here, not by the final definition: a later edit may rename it again, but this one runs as DDL.
        checkColumnName(to, `${this.#what}: rename`);
        this.#assertNewName(to, "rename", from);
        const rename = (column) => (column === from ? to : column);
        this.#schemas = Object.fromEntries(Object.entries(this.#schemas).map(([name, schema]) => [rename(name), schema]));
        this.#key = this.#key.map(rename);
        for (const [name, columns] of this.#indexes)
            this.#indexes.set(name, columns.map(rename));
        this.#before.push({ kind: "rename", from, to });
        return this;
    }
    add(name, column) {
        this.#assertBefore("add");
        this.#assertNewName(name, "add");
        const [described] = describeColumns({ [name]: column }, `${this.#what}: add`);
        if (!described.optional && (described.type === "json" || described.default === undefined)) {
            throw new Error(`${this.#what}: add: column "${name}" needs opt(...) or a default (existing rows get it)`);
        }
        this.#schemas[name] = column;
        this.#before.push({ kind: "add", name, column: columnRecord(described) });
        return this;
    }
    json(name, column) {
        this.#assertBefore("json");
        const existing = describeColumns({ [name]: this.#assertColumn(name, "json") }, this.#what)[0];
        if (existing.type !== "json")
            throw new Error(`${this.#what}: json: column "${name}" is not a json(...) column`);
        if (isOptional(column)) {
            throw new Error(`${this.#what}: json: pass json(...) itself; the column keeps its nullability`);
        }
        // A host(...) column is no json(...) one: `describeColumns` below refuses it either way.
        const schema = existing.optional
            ? opt(column)
            : column;
        const described = describeColumns({ [name]: schema }, `${this.#what}: json`)[0];
        if (described.type !== "json")
            throw new Error(`${this.#what}: json: expected a json(...) column`);
        const [before, after] = [existing.json, described.json];
        // D9 across table versions: a cell's version says which schema it was written with.
        if (after.version < before.version) {
            throw new Error(`${this.#what}: json: column "${name}" goes back from version ${before.version}`);
        }
        if (after.version === before.version && after.fingerprint !== before.fingerprint) {
            throw new Error(`${this.#what}: json: column "${name}" changes its schema at version ${before.version} (raise its version)`);
        }
        this.#schemas[name] = schema;
        this.#before.push({ kind: "json", name, column: columnRecord(described) });
        return this;
    }
    rows(patch) {
        this.#assertBefore("rows");
        if (typeof patch !== "function")
            throw new Error(`${this.#what}: rows: expected a function`);
        this.#step = { kind: "rows", table: this.#current(), patch };
        this.#phase = "after";
        return this;
    }
    update(step) {
        this.#assertBefore("update");
        const table = this.#current();
        const what = `version ${table.version} update`;
        const where = typeof step.where === "function" ? step.where(table.refs) : step.where;
        const set = typeof step.set === "function" ? step.set(table.refs) : step.set;
        this.#step = {
            kind: "update",
            table,
            where: where === undefined ? undefined : compileWhere(table, where, what),
            set: compileSet(table, set, what),
        };
        this.#phase = "after";
        return this;
    }
    drop(name) {
        this.#phase = "after";
        this.#assertColumn(name, "drop");
        if (this.#key.includes(name))
            throw new Error(`${this.#what}: drop: "${name}" is a key column`);
        for (const [index, columns] of this.#indexes) {
            if (!columns.includes(name))
                continue;
            this.#indexes.delete(index);
            this.#after.push({ kind: "dropIndex", name: index });
        }
        const { [name]: _dropped, ...schemas } = this.#schemas;
        this.#schemas = schemas;
        this.#after.push({ kind: "drop", name });
        return this;
    }
    index(name, columns) {
        this.#phase = "after";
        const what = `${this.#what}: index "${name}"`;
        if (!INDEX_NAME.test(name))
            throw new Error(`${what}: expected [a-z0-9_]+`);
        if (this.#indexes.has(name))
            throw new Error(`${what} exists`);
        // Checked against the columns at this edit: the migration creates the index here, whatever later edits do.
        const byName = new Map(describeColumns(this.#schemas, this.#what).map((column) => [column.name, column]));
        const checked = indexColumns(byName, columns, what);
        this.#indexes.set(name, checked);
        this.#after.push({ kind: "index", name, columns: checked });
        return this;
    }
    dropIndex(name) {
        this.#phase = "after";
        if (!this.#indexes.delete(name))
            throw new Error(`${this.#what}: dropIndex: no index "${name}"`);
        this.#after.push({ kind: "dropIndex", name });
        return this;
    }
    /** The new version, materialized and fingerprinted, linked to the previous one and the migration from it. */
    finish() {
        const migration = { before: this.#before, step: this.#step, after: this.#after };
        const options = { ...this.#options(), ...(this.#exposes === undefined ? {} : { exposes: this.#exposes }) };
        return new TableDefinition(this.#previous.name, options, { previous: this.#previous, migration });
    }
    /** The table as the edits so far leave it, at the new version: what a data step reads and writes. */
    #current() {
        return new TableDefinition(this.#previous.name, this.#options());
    }
    #options() {
        const version = this.#previous.version + 1;
        const options = {
            version,
            columns: { ...this.#schemas },
            key: [...this.#key],
            indexes: Object.fromEntries(this.#indexes),
        };
        // The key and indexes are names the edits kept; the constructor checks them as it checks a base's.
        return options;
    }
    #assertBefore(edit) {
        if (this.#phase === "after") {
            throw new Error(`${this.#what}: ${edit} comes before the data step and before drop, index and dropIndex`);
        }
    }
    /**
     * `name` names no column yet, also ignoring ASCII case (SQLite's column names do): checked per edit, since a later
     * `drop` cannot take back an `add` the migration runs first. A rename may change only the case of `from`.
     */
    #assertNewName(name, edit, from) {
        const folded = foldAscii(name);
        for (const existing of Object.keys(this.#schemas)) {
            if (existing !== from && foldAscii(existing) === folded) {
                throw new Error(`${this.#what}: ${edit}: column "${existing}" exists (names differing only in case collide)`);
            }
        }
    }
    #assertColumn(name, edit) {
        if (!Object.hasOwn(this.#schemas, name))
            throw new Error(`${this.#what}: ${edit}: no column "${name}"`);
        return this.#schemas[name];
    }
}
/** `name` with ASCII letters lowercased and nothing else changed, as SQLite folds identifiers. */
function foldAscii(name) {
    return name.replace(/[A-Z]+/g, (letters) => letters.toLowerCase());
}
//# sourceMappingURL=table-evolve.js.map