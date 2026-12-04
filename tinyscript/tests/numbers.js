export function main() {
    if (!Number.isNaN(Number.NaN) || Number.isFinite(Number.NaN)) return 1;
    if (Number.isNaN("NaN") || Number.isNaN() || Number.isFinite(null)) return 2;
    if (Number.isInteger(1n) || Number.isSafeInteger(true)) return 3;
    if (!Number.isFinite(Number.MIN_VALUE) || !Number.isFinite(Number.MAX_VALUE)) return 4;
    if (Number.isInteger(Number.MIN_VALUE) || !Number.isInteger(Number.MAX_VALUE)) return 5;
    if (Number.isFinite(Number.NEGATIVE_INFINITY) || Number.isNaN(Number.POSITIVE_INFINITY)) return 6;
    if (Number.isInteger(Number.NEGATIVE_INFINITY) || Number.isSafeInteger(Number.POSITIVE_INFINITY)) return 7;
    if (!Number.isSafeInteger(Number.MAX_SAFE_INTEGER) || !Number.isSafeInteger(Number.MIN_SAFE_INTEGER)) return 8;
    if (Number.isSafeInteger(Number.MAX_SAFE_INTEGER + 1) || Number.isSafeInteger(Number.MIN_SAFE_INTEGER - 1)) return 9;
    if (!Number.isSafeInteger(-0) || Number.isInteger(-2.5)) return 10;
    if (1 + Number.EPSILON === 1 || Number.MIN_VALUE / 2 !== 0) return 11;
    const set = new Set();
    if (Number.isFinite(set.add(1), set.add(2)) || set.size !== 2) return 12;
    if (!Number.isInteger(4, set.add(3)) || set.size !== 3) return 13;
    const finite = Number.isFinite;
    const nan = Number.isNaN;
    const integer = Number.isInteger;
    const safe = Number.isSafeInteger;
    if (finite === isFinite || nan === isNaN || finite.name !== "isFinite" || safe.length !== 1) return 14;
    if (finite("1") || nan(undefined) || !nan(NaN) || !integer(Number.MAX_VALUE)) return 15;
    if (safe(Number.MAX_VALUE) || !Reflect.apply(safe, null, [Number.MIN_SAFE_INTEGER])) return 16;
    return 0;
}
