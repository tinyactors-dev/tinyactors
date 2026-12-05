// Params declarations: the policy for params fields and the closed object schema checked on every get.
import { isOptional, } from "./schema.js";
import { snapshotSchema } from "./snapshot.js";
/** Reads declared params fields: each a required str(), int(), bool() or oneOf(...) of strings, constraints allowed. */
export function readParams(declared, path) {
    const fields = declared.map(([field, schema]) => {
        const fieldPath = `${path}.${field}`;
        const refused = new Error(`${fieldPath}: a param is a required str(), int(), bool() or oneOf(...) of strings`);
        if (isOptional(schema))
            throw refused;
        const snapshot = snapshotSchema(schema, fieldPath);
        if (!isParamSchema(snapshot.normal))
            throw refused;
        return [field, snapshot];
    });
    const schema = {
        type: "object",
        properties: Object.fromEntries(fields.map(([field, snapshot]) => [field, snapshot.schema])),
        required: fields.map(([field]) => field),
        additionalProperties: false,
    };
    return {
        fields: fields.map(([field]) => field),
        schema,
        normal: fields.map(([field, snapshot]) => [field, snapshot.normal]),
    };
}
/** What `joinKey` escapes in a part: its separator and the escape itself. */
const SPECIAL = /[\\|]/;
/** Joins key parts with `|`, each escaped (`\\` and `|`), so two different part lists never join to one key. */
export function joinKey(parts) {
    // Most keys have nothing to escape: joined as they are, no list mapped (a key is made per get and per hold).
    for (let index = 0; index < parts.length; index++) {
        if (SPECIAL.test(parts[index]))
            return parts.map(escapedPart).join("|");
    }
    return parts.join("|");
}
function escapedPart(part) {
    return SPECIAL.test(part) ? part.replaceAll("\\", "\\\\").replaceAll("|", "\\|") : part;
}
function isParamSchema(normal) {
    const node = normal;
    if (node.anyOf !== undefined) {
        return Object.keys(node).length === 1 && Array.isArray(node.anyOf) && node.anyOf.every(isStringLiteral);
    }
    const allowed = PARAM_KEYWORDS.get(node.type);
    return allowed !== undefined && Object.keys(node).every((key) => allowed.has(key));
}
/** Keywords a params field may use, by type. */
const PARAM_KEYWORDS = new Map([
    ["string", new Set(["type", "minLength", "maxLength", "pattern", "format"])],
    ["integer", new Set(["type", "minimum", "maximum", "exclusiveMinimum", "exclusiveMaximum", "multipleOf"])],
    ["boolean", new Set(["type"])],
]);
function isStringLiteral(branch) {
    const node = branch;
    return node.type === "string" && typeof node.const === "string" && Object.keys(node).length === 2;
}
//# sourceMappingURL=params.js.map