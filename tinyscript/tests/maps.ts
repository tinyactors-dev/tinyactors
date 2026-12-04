function lookup(m: Map<string, unknown>, key: string): unknown { return m.get(key); }

export function main() {
    const m = new Map<string, unknown>();
    if (m.size !== 0 || m.get("missing") !== undefined || m.has("missing")) return 1;
    if (m.set("status", "online").set("attempt", 7) !== m) return 2;
    if (lookup(m, "sta" + "tus") !== "online" || m.get("attempt") !== 7) return 3;
    m.set("status", undefined);
    if (!m.has("status") || m.get("status") !== undefined || m.size !== 2) return 4;

    const mixed = new Map();
    mixed.set(-0, "zero").set(NaN, -0).set(1n, true).set(1, false);
    if (mixed.get(0) !== "zero" || 1 / Number(mixed.get(NaN)) !== -Infinity) return 5;
    if (mixed.get(1n) !== true || mixed.get(1) !== false) return 6;
    mixed.set(m, m).set(mixed, null);
    if (mixed.get(m) !== m || mixed.get(mixed) !== null || mixed.has(new Map())) return 7;
    const clone = new Map(mixed);
    mixed.clear();
    if (mixed.size !== 0 || clone.size !== 6 || clone.get(m) !== m) return 8;
    if (!clone.delete(NaN) || clone.delete(NaN)) return 9;
    clone.set();
    if (!clone.has(undefined) || clone.get() !== undefined) return 10;
    clone.set("empty");
    if (!clone.has("empty") || clone.get("empty") !== undefined) return 11;

    for (let i = 0; i < 80; i++) mixed.set(i, i + 0.5);
    for (let j = 0; j < 72; j++) mixed.delete(j);
    for (let k = 80; k < 200; k++) mixed.set(k, k + 0.5);
    if (mixed.size !== 128) return 12;
    for (let n = 72; n < 200; n++) {
        if (mixed.get(n) !== n + 0.5) return 13;
    }
    const seen = new Set();
    seen.add(mixed);
    if (!seen.has(mixed) || seen.has(clone)) return 14;
    const dense = new Map(null);
    dense.set(0, "a").set(1, "b").set(2, "c");
    const copied = new Map(dense);
    if (!copied.delete(2) || copied.has(2) || copied.delete(2)) return 15;
    copied.set(2, "new").set(3, "d");
    if (dense.size !== 3 || dense.get(2) !== "c" || copied.get(2) !== "new") return 16;
    if (!copied.delete(1) || copied.has(1) || copied.get(3) !== "d") return 17;
    dense.set(50000, "sparse");
    if (dense.get(0) !== "a" || dense.get(50000) !== "sparse" || dense.has(3)) return 18;
    const reset = new Map(undefined);
    reset.set(0, true).clear();
    if (reset.has(0) || reset.set(-0, false).get(0) !== false) return 19;
    return 0;
}
