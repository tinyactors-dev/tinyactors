// The table expression language (slice 6a §6, §7; rules 10, 13, 14, 16; decision "Nullable columns and the `set`
// form"): the builders plugins write `where` and `set` with, and their compilation at staging into one data-only
// vocabulary (what the outbox and archives carry; `evaluate.ts` runs it in JavaScript, `sql.ts` renders it).
import { invalid } from "../data/internal.js";
import { columnRecord, } from "./columns.js";
import { checkScalar, encodeCell } from "./rows.js";
/** A value expression as a plugin builds it: `T` is its value, `K` its column type. Compiled when staged. */
export class Expression {
    op;
    args;
    constructor(op, args) {
        this.op = op;
        this.args = args;
    }
}
/**
 * A reference to a column of the row, as `(t) => …` callbacks get them. One of a column set (`Set.refs`) carries the
 * set's name: a condition names the side it means by it (a query's own table, a joined set, an `exists`).
 */
export class ColumnRef extends Expression {
    column;
    set;
    constructor(column, set) {
        super("col", [column]);
        this.column = column;
        this.set = set;
    }
}
/** A condition as a plugin builds it; compiled when staged or run. */
export class Condition {
    op;
    args;
    constructor(op, args) {
        this.op = op;
        this.args = args;
    }
}
/** The column equals `value` (`NULL` never matches). */
export function eq(column, value) {
    return new Condition("eq", [column, value]);
}
/** The column differs from `value` (`NULL` never matches). */
export function ne(column, value) {
    return new Condition("ne", [column, value]);
}
/** The column is below `value`. */
export function lt(column, value) {
    return new Condition("lt", [column, value]);
}
/** The column is at most `value`. */
export function lte(column, value) {
    return new Condition("lte", [column, value]);
}
/** The column is above `value`. */
export function gt(column, value) {
    return new Condition("gt", [column, value]);
}
/** The column is at least `value`. */
export function gte(column, value) {
    return new Condition("gte", [column, value]);
}
/** The column equals one of `values` (`[]` matches nothing). */
export function inArray(column, values) {
    return new Condition("inArray", [column, values]);
}
/** The column is `NULL` (an `opt(...)` column without a value). */
export function isNull(column) {
    return new Condition("isNull", [column]);
}
/** The text column starts with `prefix`, compared by code point (`""` matches every value). */
export function prefix(column, prefix) {
    return new Condition("prefix", [column, prefix]);
}
/** Every condition holds (`and()` always does). */
export function and(...conditions) {
    return new Condition("and", conditions);
}
/** Some condition holds (`or()` never does). */
export function or(...conditions) {
    return new Condition("or", conditions);
}
/** The condition does not hold (`NULL` stays `NULL`: it never matches). */
export function not(condition) {
    return new Condition("not", [condition]);
}
/**
 * `set`'s table has a row equal to the enclosing row in the matched columns (a leading prefix of the set's key or of
 * one of its declared indexes) that satisfies `inner`. In queries only.
 */
export function exists(set, match, inner) {
    return new Condition("exists", [set, match, inner?.(set.refs)]);
}
/**
 * `exists` with its inner condition as data (`compile`'s result): for a condition handed over as an argument. A
 * trust boundary: `inner` is whatever arrived, and is checked whole before anything is rendered.
 */
export function existsNode(set, match, inner) {
    return new Condition("existsNode", [set, match, inner]);
}
/** `a + b` over integers; a result outside ±(2^53 - 1) fails (rule 10). */
export function add(a, b) {
    return new Expression("add", [a, b]);
}
/** `a - b` over integers; a result outside ±(2^53 - 1) fails (rule 10). */
export function sub(a, b) {
    return new Expression("sub", [a, b]);
}
/** The larger of `a` and b` (`int` or `num`). */
export function max(a, b) {
    return new Expression("max", [a, b]);
}
/** The smaller of `a` and `b` (`int` or `num`). */
export function min(a, b) {
    return new Expression("min", [a, b]);
}
/** `a` followed by `b`. */
export function concat(a, b) {
    return new Expression("concat", [a, b]);
}
/** `value` with its prefix `from` replaced by `to`; a value without the prefix stays as it is. */
export function replacePrefix(value, from, to) {
    return new Expression("replacePrefix", [value, from, to]);
}
/** `a` unless it is `NULL`, else `b`. */
export function coalesce(a, b) {
    return new Expression("coalesce", [a, b]);
}
/** `a` where `condition` holds for the row, else `b`. */
export function when(condition, a, b) {
    return new Expression("when", [condition, a, b]);
}
/** One `ColumnRef` per column of `definition`, for its `(t) => …` callbacks. */
export function columnRefs(columns) {
    return Object.fromEntries(columns.map(({ name }) => [name, new ColumnRef(name)]));
}
/** The scope of one table: its own references, and those of the set it exposes. */
export function tableScope(table, exists) {
    return {
        name: table.name,
        exists,
        resolve: (ref) => {
            if (ref.set !== undefined && ref.set !== table.exposes?.name)
                return undefined;
            const column = table.byName.get(ref.column);
            return column === undefined ? undefined : { column, name: column.name };
        },
    };
}
/** The scope of a column set alone: its own references (`compile`, an `exists`' inner condition). */
export function setScope(set) {
    return {
        name: set.name,
        exists: true,
        resolve: (ref) => {
            const column = ref.set === set.name ? set.byName.get(ref.column) : undefined;
            return column === undefined ? undefined : { column, name: column.name };
        },
    };
}
/** The name of a joined set's column in compiled nodes, orders and cursors: `<set>:<column>`. */
export function partnerName(set, column) {
    return `${set}:${column}`;
}
/** The scope of a query of `own` joined with `set`: the partner's columns are named `<set>:<column>`. */
export function joinedScope(own, set) {
    return {
        name: own.name,
        exists: true,
        resolve: (ref) => {
            if (ref.set !== set.name)
                return own.resolve(ref);
            const column = set.byName.get(ref.column);
            return column === undefined ? undefined : { column, name: partnerName(set.name, column.name) };
        },
    };
}
/**
 * Compiles a plugin's condition over `table`'s columns for a write (a trust boundary: plugin values): known scalar
 * columns, operands of their type made storable (`invalid/args` otherwise, `undefined` included: ask with `isNull`,
 * rule 16). No `exists`.
 */
export function compileWhere(table, condition, what) {
    return compileCondition(tableScope(table, false), condition, what);
}
/** A condition over `set`'s columns as plain data (slice 14 §6), for `whereNode` and `existsNode`. */
export function compile(set, condition) {
    return compileCondition(setScope(set), condition, "compile");
}
/**
 * Compiles a plugin's condition in `scope` (a trust boundary), as `compileWhere` does for one table. The set columns
 * its `exists` use are added to `expected`.
 */
export function compileCondition(scope, condition, what, expected = new Map()) {
    if (!(condition instanceof Condition))
        throw invalid("args", `${scope.name}: ${what}: expected a condition`);
    const { op, args } = condition;
    switch (op) {
        case "and":
        case "or": {
            const nodes = args.map((each) => compileCondition(scope, each, what, expected));
            return op === "and" ? { and: nodes } : { or: nodes };
        }
        case "not":
            return { not: compileCondition(scope, args[0], what, expected) };
        case "exists":
        case "existsNode":
            return { exists: compileExists(scope, condition, what, expected) };
        case "isNull":
            return { isNull: ordered(scope, scalarColumn(scope, args[0], what), op, what).name };
        case "prefix": {
            const { column, name } = ordered(scope, scalarColumn(scope, args[0], what), op, what);
            if (column.type !== "str")
                throw invalid("args", `${scope.name}: ${what}: prefix needs a str() column`);
            return { prefix: [name, operand(column, args[1], what)] };
        }
        case "inArray": {
            const { column, name } = scalarColumn(scope, args[0], what);
            const values = args[1];
            if (!Array.isArray(values))
                throw invalid("args", `${scope.name}: ${what}: inArray needs an array`);
            return { inArray: [name, values.map((value) => operand(column, value, what))] };
        }
        default: {
            const resolved = scalarColumn(scope, args[0], what);
            if (op !== "eq" && op !== "ne")
                ordered(scope, resolved, op, what);
            // One of the six comparisons: the node's shape is `{ [op]: [column, value] }`.
            return { [op]: [resolved.name, operand(resolved.column, args[1], what)] };
        }
    }
}
/** How deep a condition handed over as data may nest (`and`, `or`, `not`, `exists`). */
export const NODE_DEPTH = 16;
/**
 * Compiles an `exists` of `scope`: the set's matched columns are a leading prefix of its key or of one of its
 * declared indexes, each of the type (and host kind) of the enclosing column it is matched to; the inner condition is
 * the callback's, compiled over the set, or a node, checked as `whereNode` checks one.
 */
function compileExists(scope, condition, what, expected) {
    // The builders' arguments (`exists`, `existsNode`): plugin values, read as unknown data.
    const [set, match, inner] = condition.args;
    if (!scope.exists)
        throw invalid("args", `${scope.name}: ${what}: exists is for queries, not for writes`);
    if (typeof match !== "object" || match === null)
        throw invalid("args", `${scope.name}: ${what}: exists needs a match`);
    const pairs = Object.entries(match).map(([name, ref]) => {
        const column = set.byName.get(name);
        const outer = ref instanceof ColumnRef ? scope.resolve(ref) : undefined;
        if (column === undefined || outer === undefined) {
            throw invalid("args", `${scope.name}: ${what}: exists(${set.name}): "${name}" is matched to no column`);
        }
        checkPair(set.name, column, outer.column, `${scope.name}: ${what}`);
        return [name, outer.name];
    });
    checkMatch(set, pairs.map(([name]) => name), `${scope.name}: ${what}`);
    let node = null;
    if (condition.op === "existsNode") {
        checkNode(inner, set, `${scope.name}: ${what}: existsNode(${set.name})`);
        node = inner;
    }
    else if (inner !== undefined)
        node = compileCondition(setScope(set), inner, what, expected);
    // What this `exists` uses of the set, as its author's `Set` declares it.
    let columns = expected.get(set.name);
    if (columns === undefined) {
        columns = new Map();
        expected.set(set.name, columns);
    }
    for (const name of [...pairs.map(([each]) => each), ...(node === null ? [] : columnsOf(node))]) {
        columns.set(name, set.byName.get(name));
    }
    return [set.name, pairs, node];
}
/**
 * The columns a condition uses of its own side: the ones it compares, and the ones its `exists` are matched to. An
 * `exists`' inner condition is another side's.
 */
export function columnsOf(node) {
    if ("and" in node)
        return node.and.flatMap(columnsOf);
    if ("or" in node)
        return node.or.flatMap(columnsOf);
    if ("not" in node)
        return columnsOf(node.not);
    if ("isNull" in node)
        return [node.isNull];
    if ("exists" in node)
        return node.exists[1].map(([, enclosing]) => enclosing);
    // The remaining nodes are `{ [op]: [column, operand] }`.
    return [Object.values(node)[0][0]];
}
/**
 * The values a condition binds in its lists: every `inArray`'s, an `exists`' inner condition included. A paged read
 * binds them on every page (`rowsPage`).
 */
export function listedValues(node) {
    if ("and" in node)
        return node.and.reduce((sum, each) => sum + listedValues(each), 0);
    if ("or" in node)
        return node.or.reduce((sum, each) => sum + listedValues(each), 0);
    if ("not" in node)
        return listedValues(node.not);
    if ("inArray" in node)
        return node.inArray[1].length;
    if ("exists" in node)
        return node.exists[2] === null ? 0 : listedValues(node.exists[2]);
    return 0;
}
/** The `exists` a condition tests on its own side (not the ones nested inside them). */
export function existsIn(node) {
    if ("and" in node)
        return node.and.flatMap(existsIn);
    if ("or" in node)
        return node.or.flatMap(existsIn);
    if ("not" in node)
        return existsIn(node.not);
    return "exists" in node ? [node.exists] : [];
}
/** Whether `key` is the canonical stored key of an address of `host`'s kind. */
function isHostKey(host, key) {
    try {
        return host.key(host.address(key), "") === key;
    }
    catch {
        return false;
    }
}
/**
 * Refuses a match that is no leading prefix of `set`'s key or of one of its declared indexes (`invalid/args`, listing
 * them): two tables are matched only by such an equality (the bounding rule, slice 14 §5).
 */
export function checkMatch(set, matched, what) {
    const paths = [set.key, ...set.indexes.values()];
    const fits = (path) => matched.length > 0 &&
        matched.length <= path.length &&
        path.slice(0, matched.length).every((column) => matched.includes(column));
    if (paths.some(fits))
        return;
    const listed = [
        `key (${set.key.join(", ")})`,
        ...[...set.indexes].map(([name, columns]) => `${name} (${columns.join(", ")})`),
    ];
    throw invalid("args", `${what}: ${set.name} is matched by (${matched.join(", ")}), no leading prefix of its ${listed.join(" or ")}`);
}
/** Refuses a pair of matched columns of different types or host kinds (`invalid/args`, naming the set's column). */
export function checkPair(set, column, outer, what) {
    const [a, b] = [columnRecord(column), columnRecord(outer)];
    if (a.type === "json" || a.type !== b.type || a.host !== b.host) {
        throw invalid("args", `${what}: ${set} column "${column.name}" and the column it is matched to differ in type`);
    }
}
/**
 * Checks a condition handed over as data against `side`'s columns (a trust boundary, slice 14 §6): one known kind
 * per node, operand shapes and types (a `host(...)` column's operands are stored keys), every column in the side, a
 * depth bound. The inner condition of a nested `exists` is over another set: its structure is checked here, its
 * columns when the read opens and the set's table is known. `invalid/args` otherwise.
 */
export function checkNode(node, side, what, depth = 0) {
    const refuse = (message) => {
        throw invalid("args", `${what}: ${message}`);
    };
    if (depth > NODE_DEPTH)
        refuse(`nested deeper than ${NODE_DEPTH}`);
    if (typeof node !== "object" || node === null || Array.isArray(node))
        refuse("a condition node is an object");
    const entries = Object.entries(node);
    if (entries.length !== 1)
        refuse("a condition node has one kind");
    const [kind, value] = entries[0];
    const column = (name) => {
        if (typeof name !== "string")
            return refuse("a column is named by a string");
        const found = side?.byName.get(name);
        if (side !== undefined && found === undefined)
            refuse(`no column "${name}" in ${side.name}`);
        if (found?.type === "json")
            refuse(`json(...) column "${name}" is not queryable`);
        return found;
    };
    const operand = (of, each) => {
        const type = typeof each;
        if (type !== "string" && type !== "boolean" && !(type === "number" && Number.isFinite(each)))
            refuse("an operand is a string, a number or a boolean");
        if (of === undefined)
            return;
        checkScalar(of.type, each, what);
        // A `host(...)` column holds canonical address keys: anything else would silently match nothing.
        if (of.type === "str" && of.host !== undefined && !isHostKey(of.host, each)) {
            refuse(`"${String(each)}" is no address key of ${of.host.kind.kind} (column "${of.name}")`);
        }
    };
    /** A `host(...)` column compares only with eq, ne and inArray, as `compile` has it. */
    const ordered = (of) => {
        if (of?.type === "str" && of.host !== undefined)
            refuse(`${kind} on host(...) column "${of.name}"`);
    };
    const pair = () => {
        if (!Array.isArray(value) || value.length !== 2)
            return refuse(`${kind} takes [column, operand]`);
        return value;
    };
    switch (kind) {
        case "and":
        case "or":
            if (!Array.isArray(value))
                return refuse(`${kind} takes an array`);
            for (const each of value)
                checkNode(each, side, what, depth + 1);
            return;
        case "not":
            return checkNode(value, side, what, depth + 1);
        case "isNull":
            ordered(column(value));
            return;
        case "inArray": {
            const [name, values] = pair();
            const of = column(name);
            if (!Array.isArray(values))
                return refuse("inArray takes an array of operands");
            for (const each of values)
                operand(of, each);
            return;
        }
        case "prefix": {
            const [name, text] = pair();
            const of = column(name);
            ordered(of);
            if (typeof text !== "string" || (of !== undefined && of.type !== "str"))
                refuse("prefix takes a str() column and a string");
            return;
        }
        case "eq":
        case "ne": {
            const [name, each] = pair();
            operand(column(name), each);
            return;
        }
        case "lt":
        case "lte":
        case "gt":
        case "gte": {
            const [name, each] = pair();
            const of = column(name);
            ordered(of);
            operand(of, each);
            return;
        }
        case "exists": {
            if (!Array.isArray(value) || value.length !== 3)
                return refuse("exists takes [set, pairs, inner]");
            const [set, pairs, inner] = value;
            if (typeof set !== "string" || !Array.isArray(pairs) || pairs.length === 0)
                return refuse("exists takes a set name and its matched pairs");
            for (const each of pairs) {
                if (!Array.isArray(each) || each.length !== 2 || typeof each[0] !== "string")
                    return refuse("an exists pair is [setColumn, column]");
                column(each[1]);
            }
            if (inner !== null)
                checkNode(inner, undefined, what, depth + 1);
            return;
        }
        default:
            return refuse(`unknown kind "${kind}"`);
    }
}
/**
 * Compiles a plugin's `set` (plain values or a callback's result) for `table` (a trust boundary): known non-key
 * columns (rule 13), at least one (rule 14), `undefined` clearing an `opt(...)` column as the explicit `null` (a
 * `null` value is a `json(...)` cell's JSON `null`, refused for other columns), an
 * expression whose result may be `NULL` only for an `opt(...)` column; integer arithmetic only on `int` columns.
 */
export function compileSet(table, set, what) {
    if (typeof set !== "object" || set === null || Array.isArray(set)) {
        throw invalid("args", `${table.name}: ${what}: expected an object of column values`);
    }
    const entries = Object.entries(set);
    if (entries.length === 0)
        throw invalid("args", `${table.name}: ${what}: the set is empty`);
    const node = {};
    for (const [name, value] of entries) {
        const column = table.byName.get(name);
        if (column === undefined)
            throw invalid("args", `${table.name}: ${what}: no column "${name}"`);
        if (table.key.includes(name)) {
            throw invalid("args", `${table.name}: ${what}: key column "${name}" cannot change (delete and put)`);
        }
        const where = `${what}: column "${name}"`;
        if (value === undefined) {
            if (!column.optional)
                throw invalid("args", `${table.name}: ${where} is not opt(...) and cannot be cleared`);
            node[name] = null;
        }
        else if (value === null && column.type !== "json") {
            // A row never holds an explicit `null` (decision "Nullable columns and the set form"); a JSON `null` is a value.
            throw invalid("args", `${table.name}: ${where}: null is no ${column.type} value (undefined clears)`);
        }
        else if (value instanceof Expression) {
            if (column.type === "json" || column.host !== undefined)
                throw invalid("args", `${table.name}: ${where}: ${column.type === "json" ? "json" : "host"}(...) columns take plain values`);
            const compiled = compileExpr(table, value, column.type, where);
            if (compiled.nullable && !column.optional) {
                throw invalid("args", `${table.name}: ${where}: the expression may be NULL; the column is not opt(...)`);
            }
            node[name] = compiled.node;
        }
        else if (column.type === "json") {
            node[name] = { json: encodeCell(column, value, `${table.name}: ${where}`).stored };
        }
        else
            node[name] = encodeCell(column, value, `${table.name}: ${where}`).stored;
    }
    return node;
}
function compileExpr(table, value, type, what) {
    if (!(value instanceof Expression)) {
        if (value === undefined || value === null)
            return { node: null, nullable: true };
        return { node: checkScalar(type, value, `${table.name}: ${what}`), nullable: false };
    }
    const { op, args } = value;
    const refuse = (message) => {
        throw invalid("args", `${table.name}: ${what}: ${message}`);
    };
    switch (op) {
        case "col": {
            const column = table.byName.get(args[0]) ?? refuse(`no column "${String(args[0])}"`);
            if (column.type !== type)
                refuse(`column "${column.name}" is ${column.type}, not ${type}`);
            if (column.type === "str" && column.host !== undefined)
                refuse(`host(...) column "${column.name}" holds addresses`);
            return { node: { col: column.name }, nullable: column.optional };
        }
        case "add":
        case "sub":
        case "max":
        case "min":
        case "concat": {
            const types = op === "concat" ? ["str"] : op === "add" || op === "sub" ? ["int"] : ["int", "num"];
            if (!types.includes(type))
                refuse(`${op} gives ${types.join(" or ")}, the column is ${type}`);
            const [a, b] = [compileExpr(table, args[0], type, what), compileExpr(table, args[1], type, what)];
            // The operation's shape is `{ [op]: [a, b] }`.
            return { node: { [op]: [a.node, b.node] }, nullable: a.nullable || b.nullable };
        }
        case "coalesce": {
            const [a, b] = [compileExpr(table, args[0], type, what), compileExpr(table, args[1], type, what)];
            return { node: { coalesce: [a.node, b.node] }, nullable: a.nullable && b.nullable };
        }
        case "replacePrefix": {
            if (type !== "str")
                refuse(`replacePrefix gives str, the column is ${type}`);
            const subject = compileExpr(table, args[0], type, what);
            const [from, to] = [args[1], args[2]].map((each) => checkScalar("str", each, `${table.name}: ${what}`));
            return { node: { replacePrefix: [subject.node, from, to] }, nullable: subject.nullable };
        }
        case "when": {
            const condition = compileWhere(table, args[0], what);
            const [a, b] = [compileExpr(table, args[1], type, what), compileExpr(table, args[2], type, what)];
            return { node: { when: [condition, a.node, b.node] }, nullable: a.nullable || b.nullable };
        }
    }
}
/** The column a condition compares: a reference to a known scalar column of `scope`. */
function scalarColumn(scope, ref, what) {
    if (!(ref instanceof ColumnRef))
        throw invalid("args", `${scope.name}: ${what}: expected a column reference`);
    const resolved = scope.resolve(ref);
    if (resolved === undefined)
        throw invalid("args", `${scope.name}: ${what}: no column "${ref.column}"`);
    if (resolved.column.type === "json")
        throw invalid("args", `${scope.name}: ${what}: json(...) column "${ref.column}" is not queryable`);
    return resolved;
}
/** `resolved` for a comparison by order, `isNull` or `prefix`: a `host(...)` column compares only with eq, ne, inArray. */
function ordered(scope, resolved, op, what) {
    const { column } = resolved;
    if (column.type === "str" && column.host !== undefined) {
        throw invalid("args", `${scope.name}: ${what}: ${op} on host(...) column "${column.name}" (eq, ne, inArray only)`);
    }
    return resolved;
}
/**
 * An operand compared with `column`, made storable (an address as its key for a `host(...)` column); `undefined` and
 * `null` are refused (rule 16).
 */
function operand(column, value, what) {
    if (value === undefined || value === null) {
        throw invalid("args", `${what}: column "${column.name}" compared with ${String(value)}; ask with isNull`);
    }
    // `scalarColumn` refused json columns.
    return encodeCell(column, value, `${what}: column "${column.name}"`).stored;
}
//# sourceMappingURL=expression.js.map