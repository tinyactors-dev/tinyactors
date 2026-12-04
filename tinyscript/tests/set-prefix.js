export function main() {
    const ids = new Set([0, 1, 2, 3]);
    const archived = new Set(ids);
    if (ids.has(4) || ids.has(1.5) || ids.has("2") || !ids.has(-0)) return 1;
    if (!ids.delete(3) || ids.delete(4) || ids.size !== 3 || archived.size !== 4) return 2;
    if (!ids.delete(1)) return 3;
    ids.add(1);
    const cursor = ids.values();
    if (cursor.next().value !== 0 || cursor.next().value !== 2) return 4;
    ids.clear();
    ids.add("queued");
    if (cursor.next().value !== "queued" || !cursor.next().done) return 5;
    return archived.has(3) ? 0 : 6;
}
