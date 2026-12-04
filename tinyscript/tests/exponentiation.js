function id(x) { return x; }

export function main() {
    if (2 ** 3 ** 2 !== 512 || (2 ** 3) ** 2 !== 64 || 2 * 3 ** 2 + 1 !== 19) return 1;
    if (2 ** -2 !== 0.25 || (-2) ** 3 !== -8 || 4 ** (-(1 ** 2)) !== 0.25) return 2;
    if (1 / ((-0) ** 3) !== -Infinity || 1 / ((-0) ** 2) !== Infinity) return 3;
    if (NaN ** 0 !== 1 || !Number.isNaN(1 ** Infinity) || !Number.isNaN((-3) ** 0.5)) return 4;
    if (3n ** 40n !== 12157665459056928801n || id(-3n) ** 5n !== -243n) return 5;
    if ((-1n) ** 340282366920938463463374607431768211456n !== 1n || 0n ** 0n !== 1n) return 6;
    if ("4" ** id("3") !== 64 || Math.pow("9", "0.5") !== 3 || Math.pow(undefined, 0) !== 1) return 7;
    if (!Number.isNaN(Math.pow()) || !Number.isNaN(Math.pow(1))) return 8;
    let effects = 0;
    function later(n) { effects = 10 * effects + n; return n; }
    if (later(2) ** later(3) ** later(2) !== 512 || effects !== 232) return 9;
    if (Math.pow(3, 2, later(1)) !== 9 || effects !== 2321) return 10;
    try { Math.pow(1n, later(2), later(3)); return 11; } catch (e) { if (e.name !== "TypeError" || effects !== 232123) return 12; }
    try { id(3n) ** -1n; return 13; } catch (e) { if (e.name !== "RangeError") return 14; }
    try { id(3) ** 2n; return 15; } catch (e) { if (e.name !== "TypeError") return 16; }
    let numeric = 3, big = 3n;
    numeric **= 3; big **= 4n;
    if (numeric !== 27 || big !== 81n) return 17;
    let captured = 2;
    const raise = () => { captured **= 3; };
    raise();
    if (captured !== 8) return 18;
    const power = Math.pow;
    if (power.length !== 2 || power.name !== "pow" || power(2, 4) !== 16 ||
        Reflect.apply(power, null, [2, 5]) !== 32) return 19;
    return 0;
}
