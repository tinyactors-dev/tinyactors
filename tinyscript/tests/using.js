// using declarations in blocks: resources disposed of in reverse order however the block is
// left (its end, break, continue, return, throw), null and undefined skipped, a disposal's error
// suppressing the one being thrown. Returns 0 when every check holds.
export function main() {
    let log = "";
    const resource = (name) => ({ [Symbol.dispose]() { log += name; } });
    {
        using a = resource("a"), none = null;
        using b = resource("b");
        log += "-";
    }
    if (log !== "-ba") return 1;
    log = "";
    for (let i = 0; i < 3; i++) {
        using c = resource(String(i));
        if (i === 0) continue;
        if (i === 2) break;
        log += "+";
    }
    if (log !== "0+12") return 2;
    log = "";
    function f() { using r = resource("f"); return "r"; }
    if (f() !== "r" || log !== "f") return 3;
    log = "";
    try {
        using t = resource("t");
        throw new Error("thrown");
    } catch (e) {
        if (e.message !== "thrown" || log !== "t") return 4;
    }
    const failing = (name) => ({ [Symbol.dispose]() { throw new Error(name); } });
    try {
        using u = failing("u");
        using v = failing("v");
        throw new Error("body");
    } catch (e) {
        if (!(e instanceof SuppressedError) || e.error.message !== "u") return 5;
        if (!(e.suppressed instanceof SuppressedError) || e.suppressed.error.message !== "v") return 6;
        if (e.suppressed.suppressed.message !== "body") return 7;
    }
    try { { using w = failing("w"); } return 8; } catch (e) { if (e.message !== "w") return 9; }
    try { using n = 1; return 10; } catch (e) { if (!(e instanceof TypeError)) return 11; }
    try { using o = {}; return 12; } catch (e) { if (!(e instanceof TypeError)) return 13; }
    let self;
    { using s = { [Symbol.dispose]() { self = this; } }; log = s; }
    if (self !== log) return 14;
    return 0;
}
