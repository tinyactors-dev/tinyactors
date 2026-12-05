// Planned globals (d-planned-globals): feature detection sees them absent, and code
// that only tests for them, or names them on a line it never runs, runs.
function check(condition) { if (!condition) throw new Error("planned globals"); }

export function main() {
    check(typeof Atomics === "undefined");
    check(typeof Uint16Array === "undefined");
    check(typeof globalThis.Temporal === "undefined");
    check(!("Proxy" in globalThis));
    check(Object.getOwnPropertyNames(globalThis).indexOf("Float64Array") < 0);
    const lengthOf = typeof Uint16Array !== "undefined" && Uint16Array.prototype;
    check(lengthOf === false);
    if (typeof DataView === "function") return new DataView(new ArrayBuffer(1)).byteLength;
    return 0;
}
