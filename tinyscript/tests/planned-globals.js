// Planned globals (d-planned-globals): feature detection sees them absent, and code
// that only tests for them, or names them on a line it never runs, runs.
function check(condition) { if (!condition) throw new Error("planned globals"); }

export function main() {
    check(typeof Atomics === "undefined");
    check(typeof WebAssembly === "undefined");
    check(typeof globalThis.WebAssembly === "undefined");
    check(!("Atomics" in globalThis));
    check(Object.getOwnPropertyNames(globalThis).indexOf("WebAssembly") < 0);
    const lengthOf = typeof WebAssembly !== "undefined" && WebAssembly.Module;
    check(lengthOf === false);
    if (typeof WebAssembly === "object") return WebAssembly.Module ? 1 : 2;
    return 0;
}
