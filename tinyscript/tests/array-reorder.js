export function main() {
    const a = [1, 2, 3, 4];
    if (a.reverse() !== a || a.join() !== "4,3,2,1") return 1;
    const holes = [1, , 3, , ];
    holes.reverse();
    if (holes.length !== 4 || Object.hasOwn(holes, 0) || holes[1] !== 3 || Object.hasOwn(holes, 2) || holes[3] !== 1) return 2;
    const rec = {length: 3, 0: "a", 1: "b"};
    Array.prototype.reverse.call(rec);
    if (Object.hasOwn(rec, 0) || rec[1] !== "b" || rec[2] !== "a") return 3;
    const s = [1, 2, 3];
    if (s.shift() !== 1 || s.length !== 2 || s[0] !== 2 || s[1] !== 3 || [].shift() !== undefined) return 4;
    const r2 = {length: 2, 0: "x", 1: "y"};
    if (Array.prototype.shift.call(r2) !== "x" || r2.length !== 1 || r2[0] !== "y" || Object.hasOwn(r2, 1)) return 5;
    const u = [3];
    if (u.unshift(1, 2) !== 3 || u.join() !== "1,2,3" || u.unshift() !== 3) return 6;
    const r3 = {length: 1, 0: "z"};
    if (Array.prototype.unshift.call(r3, "y") !== 2 || r3[0] !== "y" || r3[1] !== "z") return 7;
    try { Array.prototype.unshift.call({length: 2 ** 53 - 1}, 1); return 8; } catch (e) { if (e.name !== "TypeError") return 9; }
    const f = [1, 2, 3, 4, 5];
    if (f.fill(0, 1, -1) !== f || f.join() !== "1,0,0,0,5" || [1, 2].fill(9).join() !== "9,9") return 10;
    if (Array.prototype.fill.call({length: 2}, "q")[1] !== "q") return 11;
    if ([1, 2, 3, 4, 5].copyWithin(0, 3).join() !== "4,5,3,4,5") return 12;
    if ([1, 2, 3, 4, 5].copyWithin(1, 0, 3).join() !== "1,1,2,3,5") return 13;
    if ([1, 2, 3, 4, 5].copyWithin(-2, -4, -3).join() !== "1,2,3,2,5") return 14;
    const c = [1, , 3];
    c.copyWithin(0, 1);
    if (Object.hasOwn(c, 0) || c[1] !== 3 || c[2] !== 3) return 15;
    if (Array.prototype.reverse.length !== 0 || Array.prototype.unshift.length !== 1 ||
        Array.prototype.fill.length !== 1 || Array.prototype.copyWithin.length !== 2) return 16;
    const frozen = Object.freeze([1, 2]);
    try { frozen.reverse(); return 17; } catch (e) { if (e.name !== "TypeError") return 18; }
    return 0;
}
