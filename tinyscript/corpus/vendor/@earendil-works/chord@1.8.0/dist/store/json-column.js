// `json(schema, { version, migrate? })` table columns (decision "The `json(...)` column helper", W11): one JSON `TEXT`
// cell with its own version, typed when read, migrated on access (the result checked once, R8), never walked on write
// (R9).
import { fingerprintOf } from "../contracts/internal.js";
import { snapshotSchema } from "../contracts/snapshot.js";
import { ChordError } from "../data/index.js";
import { validatorFor } from "../data/internal.js";
import { chordMetrics } from "../telemetry.js";
/** A column holding one JSON value of `schema` per row, at `version`; wrap it in `opt(...)` to make it nullable. */
export function json(schema, options) {
    // Typed as the cells' schema, so `opt(...)` and `Static` take it; the table reads its `json` field.
    return { json: new JsonColumn(schema, options.version, options.migrate) };
}
/** A `json(...)` column's definition: its schema snapshot, version and fingerprint, and the read of a stored cell. */
export class JsonColumn {
    schema;
    version;
    /** The fingerprint of the schema's normal form, recorded with the table: the same version with another is `broken`. */
    fingerprint;
    #migrate;
    constructor(schema, version, migrate) {
        // Declaration policy: JavaScript callers reach this check.
        if (!Number.isSafeInteger(version) || version < 1)
            throw new Error(`json(...): version ${version} is not a positive integer`);
        const snapshot = snapshotSchema(schema, "json(...)");
        this.schema = snapshot.schema;
        this.version = version;
        this.fingerprint = fingerprintOf(snapshot.normal);
        this.#migrate = migrate;
    }
    /**
     * The value of a stored cell written at `version`: parsed; an older one migrated and checked once (R8, counted). A
     * newer version, a missing or throwing `migrate` and an invalid result throw `unavailable` (`what` names the cell);
     * the caller fails the owner (slice 6a §1.4), the data stays.
     */
    read(text, version, what, context) {
        const value = JSON.parse(text);
        if (version === this.version)
            return value;
        if (version > this.version)
            throw refused(`${what}: stored at version ${version}, newer than ${this.version}`);
        if (this.#migrate === undefined)
            throw refused(`${what}: no migrate from version ${version} to ${this.version}`);
        let migrated;
        try {
            migrated = this.#migrate(value, version);
        }
        catch (error) {
            throw refused(`${what}: migrate from version ${version} threw`, error);
        }
        chordMetrics(context.telemetry.metrics).counter("chord.data.validations").add(1);
        if (!validatorFor(this, context).check(migrated)) {
            throw refused(`${what}: migrate from version ${version} does not match the schema`);
        }
        return migrated;
    }
}
/** The error of a cell the code cannot read: the owner fails `broken` with it. */
function refused(message, cause) {
    return new ChordError({ code: "unavailable", message }, cause === undefined ? undefined : { cause });
}
//# sourceMappingURL=json-column.js.map