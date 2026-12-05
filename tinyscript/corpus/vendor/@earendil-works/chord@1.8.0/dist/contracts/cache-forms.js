// The forms of a cached table's indexes (ERNDL-1354, design §10 "Cached tables"): declarations over a row's own
// columns, never functions. `byEq(...columns, { where? })` files the rows sharing those values; `byPrefix(column, {
// eq?, where? })` files a row under every prefix of a text column that ends at `/`, its own value included, within
// equal values of the `eq` columns; an ordered index is `{ by: byEq(...), order, direction? }`. A table owner's
// `self.cache` spec declares them over its table's columns, a `cached` member's facts over the row schema; their normal
// forms are what the member check compares and the contract's fingerprint holds.
/** An index of the rows sharing the values of `columns` (`byEq`). */
export class ByEq {
    kind = "eq";
    columns;
    where;
    constructor(columns, where) {
        this.columns = columns;
        this.where = where;
    }
}
/**
 * An index of the rows under each `/`-ending prefix of a text column, their own value included, within equal values of
 * the `eq` columns (`byPrefix`).
 */
export class ByPrefix {
    kind = "prefix";
    column;
    eq;
    where;
    constructor(column, eq, where) {
        this.column = column;
        this.eq = eq;
        this.where = where;
    }
}
export function byEq(...args) {
    const last = args.at(-1);
    const options = typeof last === "object" ? last : undefined;
    const columns = (options === undefined ? args : args.slice(0, -1));
    return new ByEq(columns, options?.where);
}
/**
 * Each row under every prefix of text column `column` that ends at `/`, its own value included (`pi/a/s/` is in
 * `pi/`, `pi/a/` and `pi/a/s/`), within equal values of `eq`'s columns (none by default). With `where`, only rows whose
 * own columns match it. Read with the prefix, then the `eq` values: `get("pi/team/", "person/ann")`.
 */
export function byPrefix(column, options = {}) {
    return new ByPrefix(column, (options.eq ?? []), options.where);
}
/** The normal form of index form `form`: its kind, columns and `where`, as plain JSON (`where` sorted by column). */
export function formNormal(form) {
    const where = whereNormal(form.where);
    return form.kind === "eq" ? { eq: [...form.columns], where } : { prefix: form.column, eq: [...form.eq], where };
}
/** The normal form of ordered form `form`: its `by`'s, its order and its direction. */
export function orderedNormal(form) {
    return { by: formNormal(form.by), order: [...form.order], direction: form.direction ?? "asc" };
}
/** `where`'s entries sorted by column, as `[column, value]` pairs: an index's, or a cache's own (its rows). */
export function whereNormal(where) {
    return Object.entries(where ?? {})
        .sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))
        .map(([column, value]) => [column, value]);
}
//# sourceMappingURL=cache-forms.js.map