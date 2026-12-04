function kind(value: unknown): string { return typeof value; }
function update(m: Map<string, number>) {
    m.set("calls", Number(m.get("calls") ?? 0) + 1);
    return 17;
}
export function main() {
    if (kind(null) !== "object" || kind(undefined) !== "undefined" || kind(0n) !== "bigint") return 1;
    if (kind(new Map()) !== "object" || kind(new Set()) !== "object") return 2;
    if (kind(false) !== "boolean" || kind("hi") !== "string" || kind(NaN) !== "number") return 3;
    if (typeof (missing) !== "undefined" || typeof kind !== "function" || typeof Map !== "function") return 4;
    if (typeof typeof 3 !== "string" || typeof Math !== "object") return 5;
    const values = new Map<string, number>();
    if (typeof update(values) !== "number" || values.get("calls") !== 1) return 6;
    if (typeof (false ? update(values) : "later") !== "string" || values.get("calls") !== 1) return 7;
    const seen = new Set();
    seen.add(kind(7));
    if (!seen.has("number") || kind(null).length !== 6) return 8;
    if (false) {
        const skipped = typeof pending;
        let pending = 0;
    }
    return 0;
}
