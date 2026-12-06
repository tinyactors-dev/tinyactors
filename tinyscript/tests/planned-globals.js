// Planned globals (d-planned-globals): feature detection sees them absent, and code
// that only tests for them, or names them on a line it never runs, runs.
function check(condition) { if (!condition) throw new Error("planned globals"); }

export function main() {
    check(typeof Atomics === "undefined");
    check(typeof DisposableStack === "undefined");
    check(typeof globalThis.WebAssembly === "undefined");
    check(!("Atomics" in globalThis));
    check(Object.getOwnPropertyNames(globalThis).indexOf("AsyncDisposableStack") < 0);
    const lengthOf = typeof DisposableStack !== "undefined" && DisposableStack.prototype;
    check(lengthOf === false);
    if (typeof WebAssembly === "object") return WebAssembly.Module ? 1 : 2;
    return 0;
}
