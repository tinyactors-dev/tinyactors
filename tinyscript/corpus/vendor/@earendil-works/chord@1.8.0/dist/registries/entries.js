// Table helpers for `compose` (slice 8 §1, Q8): a map by key (the first by plugin name wins, duplicates reported) and
// an ordered list; both keep each item's plugin, so a use site reports the contributor of an entry that throws.
/**
 * A map of every entry's keyed items (`entriesOf`, e.g. its routes), in table order: a key taken already is reported
 * through `report` (`compose`'s) naming both plugins, and the first by plugin name keeps it.
 */
export function keyedEntries(table, entriesOf, report) {
    const map = new Map();
    for (const entry of table) {
        const items = entriesOf(entry.value);
        if (items === undefined)
            continue;
        for (const [key, value] of Object.entries(items)) {
            const taken = map.get(key);
            if (taken !== undefined) {
                report({ message: `"${key}" is contributed twice`, plugins: [taken.plugin, entry.plugin] });
                continue;
            }
            map.set(key, item(value, entry.plugin, entry.type));
        }
    }
    return map;
}
/**
 * Every entry's items (`itemsOf`) in one list: in table order, or sorted by `orderOf` (a phase's index, for example),
 * table order kept among equals.
 */
export function orderedEntries(table, itemsOf, orderOf) {
    const items = [];
    for (const entry of table) {
        for (const value of itemsOf(entry.value) ?? [])
            items.push(item(value, entry.plugin, entry.type));
    }
    // `sort` is stable: equal orders keep table order.
    if (orderOf !== undefined)
        items.sort((a, b) => orderOf(a.value) - orderOf(b.value));
    return items;
}
function item(value, plugin, type) {
    return type === undefined ? { value, plugin } : { value, plugin, type };
}
//# sourceMappingURL=entries.js.map