// Table columns (decisions "Flat columns", "Nullable columns and the `set` form", "Restricted names", "Documents and
// table rows can belong to a host"): the restricted subset of L1's helpers a table's `columns` take (`str int num
// bool`, `opt(...)` of them, `json(...)`, `host(...)`, defaults), their types for rows, keys and column references, and
// the column descriptors and records the store keeps.
import { isOptional } from "../contracts/schema.js";
import { HostColumn } from "./host-column.js";
import { JsonColumn } from "./json-column.js";
import { storedText } from "./text.js";
/** The column name rule (decision "Restricted names"). */
export const COLUMN_NAME = /^[A-Za-z_][A-Za-z0-9_]*$/;
/**
 * The columns of `columns` in declaration order, checked (declaration policy: JavaScript callers reach it): names
 * `[A-Za-z_][A-Za-z0-9_]*` without two equal ignoring ASCII case, only the helpers' types, no bounds or patterns (a
 * bulk `set` could not keep them), a default of the column's type and not on an `opt(...)` column.
 */
export function describeColumns(columns, table) {
    const seen = new Set();
    return Object.entries(columns).map(([name, schema]) => {
        checkColumnName(name, table);
        const folded = name.toLowerCase();
        if (seen.has(folded))
            throw new Error(`${table}: column "${name}" differs from another only in case`);
        seen.add(folded);
        return describeColumn(name, schema, `${table}: column "${name}"`);
    });
}
/** Throws unless `name` follows the column name rule (declaration policy); `what` names the table or the edit. */
export function checkColumnName(name, what) {
    if (!COLUMN_NAME.test(name))
        throw new Error(`${what}: column "${name}": expected [A-Za-z_][A-Za-z0-9_]*`);
}
const SCALAR_TYPES = {
    string: "str",
    integer: "int",
    number: "num",
    boolean: "bool",
};
function describeColumn(name, column, what) {
    const optional = isOptional(column);
    // Declaration policy: a JavaScript caller may pass any schema, so its fields are read as unknown data.
    const fields = (optional ? column.schema : column);
    const json = fields.json;
    if (json instanceof JsonColumn)
        return { name, type: "json", optional, json };
    const host = fields.host;
    if (host instanceof HostColumn) {
        if (optional)
            throw new Error(`${what}: a host(...) column is not opt(...)`);
        return { name, type: "str", optional, default: undefined, host };
    }
    const type = SCALAR_TYPES[String(fields.type)];
    if (type === undefined)
        throw new Error(`${what}: expected str(), int(), num(), bool(), opt(...) or json(...)`);
    for (const key of Object.keys(fields)) {
        if (key !== "type" && key !== "default")
            throw new Error(`${what}: "${key}" is not supported in a table column`);
    }
    const value = fields.default;
    if (value !== undefined) {
        if (optional)
            throw new Error(`${what}: an opt(...) column has no default`);
        checkDefault(type, value, what);
    }
    return { name, type, optional, default: value };
}
function checkDefault(type, value, what) {
    const valid = type === "str"
        ? typeof value === "string" && storedText(value, what) === value
        : type === "int"
            ? Number.isSafeInteger(value)
            : type === "num"
                ? typeof value === "number" && Number.isFinite(value)
                : typeof value === "boolean";
    if (!valid)
        throw new Error(`${what}: the default ${JSON.stringify(value)} is not a ${type} value`);
}
/** The record of `column` in the `table` write. */
export function columnRecord(column) {
    const optional = column.optional ? { optional: true } : {};
    if (column.type === "json") {
        return { type: "json", ...optional, version: column.json.version, fingerprint: column.json.fingerprint };
    }
    if (column.host !== undefined)
        return { type: "str", host: column.host.kind.kind };
    return { type: column.type, ...optional, ...(column.default === undefined ? {} : { default: column.default }) };
}
//# sourceMappingURL=columns.js.map