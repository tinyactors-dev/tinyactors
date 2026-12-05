// Planned globals (d-planned-globals): feature detection sees them absent, and code
// that only tests for them, or names them on a line it never runs, runs.
function check(condition) { if (!condition) throw new Error("planned globals"); }

export function main() {
    check(typeof Atomics === "undefined");
    check(typeof BigUint64Array === "undefined");
    check(typeof globalThis.Temporal === "undefined");
    check(!("Atomics" in globalThis));
    check(Object.getOwnPropertyNames(globalThis).indexOf("BigInt64Array") < 0);
    const lengthOf = typeof BigUint64Array !== "undefined" && BigUint64Array.prototype;
    check(lengthOf === false);
    if (typeof Temporal === "object") return Temporal.Now ? 1 : 2;
    return 0;
}
