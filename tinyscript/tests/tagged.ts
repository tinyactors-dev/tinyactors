function choose(text: boolean): number | string {
    if (text) return "online";
    return 17;
}

function first(a: unknown, b: unknown): unknown { return a ?? b; }
function second(a: unknown, b: unknown): unknown { return b; }
function pass(a: unknown): unknown { return a; }

function inferred(label: boolean) {
    if (label) return "live";
    return 17;
}
function maybe(yes: boolean) { if (yes) return true; }
function joined(yes: boolean) { return yes ? pass("ok") : 3n; }

export function main() {
    if (choose(false) !== 17 || "online" !== choose(true)) return 1;
    let value: unknown = 0;
    if (value) return 2;
    value = "running";
    if (!value || value !== "run" + "ning") return 3;
    value = 9007199254740993n;
    if (value !== 9007199254740992n + 1n || !value) return 4;
    value = undefined;
    if (value || first(value, "fallback") !== "fallback") return 5;
    if (first(null, 42) !== 42 || first(false, 42) !== false) return 6;
    if (first(-0, 3) !== 0 || second("skip", 2) !== 2) return 7;
    value = NaN;
    if (value || value === value || pass(0n) === pass(0)) return 8;
    const set = new Set();
    value = set;
    if (!value || value !== set || value === new Set()) return 9;
    if (first(first(null, null), "nested") !== "nested") return 10;
    if (pass(0n) || pass("") || !pass(true)) return 11;
    if (inferred(true) !== "live" || inferred(false) !== 17) return 12;
    if (maybe(true) !== true || maybe(false) !== undefined) return 13;
    if (joined(true) !== "ok" || joined(false) !== 3n) return 14;
    if ((false || inferred(false)) !== 17 || (0 && pass("later")) !== 0) return 15;
    if (Number(pass(17n)) !== 17 || +pass("1e2") !== 100 || BigInt(pass("23")) !== 23n) return 16;
    if (!Number.isNaN(pass(NaN)) || Number.isNaN(pass("NaN")) || Number.isInteger(pass(0.5))) return 17;
    if (!Number.isSafeInteger(pass(9007199254740991)) || Number.isSafeInteger(pass(9007199254740992))) return 18;
    set.add(pass(NaN));
    if (!set.has(pass(NaN)) || !set.delete(pass(NaN)) || set.size !== 0) return 19;
    if (undefined !== pass(undefined) || pass(null) !== null || pass(0) === false) return 20;
    const token = Symbol('same');
    if (token !== pass(token) || pass(token) === Symbol('same')) return 21;
    if (pass({}) === {} || pass(false) !== false || pass(null) === undefined) return 22;
    return 0;
}
