// Document definitions: `defineDocument(name, ...)`, its fingerprint, the one check of a definition's `initial()` (R8),
// the checked `migrate` of an older value and, for a persisted document, its checkpoint rule (slice 6a §10).
import { schemaFingerprint } from "../contracts/index.js";
import { checkName, kindParams } from "../contracts/internal.js";
import { validatorFor } from "../data/internal.js";
import { chordMetrics } from "../telemetry.js";
export function defineDocument(name, options) {
    checkName(name, "A document name");
    const { schema, version, initial, migrate, keyed, persist, checkpointWhen } = options;
    // Declaration policy: only a declared host kind keys documents (its params decode the keys).
    if (keyed !== undefined && typeof keyed !== "boolean")
        kindParams(keyed);
    return new DocumentDefinition(name, schema, version, initial, migrate, keyed ?? false, persist ?? false, checkpointWhen);
}
const NEVER = () => false;
/** A declared document; `T` is its value, `K` what it is keyed by, `P` whether it is persisted. */
export class DocumentDefinition {
    name;
    schema;
    version;
    /** Whether it is keyed: by string keys or by addresses. */
    keyed;
    /** The host kind whose addresses key it (a declared `hostKind`); `undefined` for string keys and singletons. */
    host;
    persist;
    /**
     * `hash64` of the schema's normal form (descriptions and titles ignored), computed once: the same version with
     * another fingerprint is a schema changed without a version bump.
     */
    fingerprint;
    #initial;
    #migrate;
    /** Method-typed so that a definition of a narrower `T` still is a `DocumentDefinition<JsonObject, ...>`. */
    #checkpointWhen;
    #checked = false;
    constructor(name, schema, version, initial, migrate, keyed, persist, checkpointWhen) {
        this.name = name;
        this.schema = schema;
        this.version = version;
        this.#initial = initial;
        this.#migrate = migrate;
        this.keyed = keyed !== false;
        this.host = typeof keyed === "boolean" ? undefined : keyed;
        this.persist = persist;
        this.#checkpointWhen = checkpointWhen ?? NEVER;
        this.fingerprint = schemaFingerprint(schema, name);
    }
    /** Whether a persisted document's change is stored as a new base (its `checkpointWhen`); never asked in memory. */
    checkpointWhen(value, ops, info) {
        return this.#checkpointWhen(value, ops, info);
    }
    /** A fresh `initial()` value; the first is checked against the schema (counted), later ones are not (R8). */
    initial(context) {
        const value = this.#initial();
        if (this.#checked)
            return value;
        this.#check(value, "initial()", context);
        this.#checked = true;
        return value;
    }
    /**
     * `old`, a value of version `from`, migrated to this version and checked against the schema once, as it is
     * produced (R8, counted). Throws without a `migrate` (the access is refused, the data kept) and when the result does
     * not match.
     */
    migrate(old, from, context) {
        if (this.#migrate === undefined) {
            throw new Error(`${this.name}: no migrate from version ${from} to ${this.version}`);
        }
        const value = this.#migrate(old, from);
        this.#check(value, `migrate() from version ${from}`, context);
        return value;
    }
    #check(value, what, context) {
        chordMetrics(context.telemetry.metrics).counter("chord.data.validations").add(1);
        if (!validatorFor(this, context).check(value)) {
            throw new Error(`${this.name}: ${what} does not match the schema`);
        }
    }
}
//# sourceMappingURL=definition.js.map