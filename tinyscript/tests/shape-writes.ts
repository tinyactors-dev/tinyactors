interface Entry { left: number; score: number; right: number }
type Score = {score: number};
function update(target: Entry, amount: number) { return target.score += amount; }
function replace(target: Entry, value: any) { return target.score = value; }
function swap(value: any) {
    let local: Entry = {left: 10, score: 2, right: -5};
    const initial = local.score;
    local = value;
    return (local.score += initial);
}
function get(value: any) { return value.score; }
function setProto(target: { __proto__: any }, value: any) { return target.__proto__ = value; }
function shrink(value: {length: number}) { return value.length = 1; }
function changePi(value: {PI: number}) { value.PI = 0; }
function captured(value: any) {
    const row: Score = value;
    const assign = (n: number) => row.score = n;
    return assign(10);
}

export function main() {
    const fit = {left: 7, score: 4, right: 3};
    if (get(fit) !== 4 || update(fit, 2) !== 6 || get(fit) !== 6) return 1;
    const reordered = {score: 41, right: 80, left: 16};
    if (swap(reordered) !== 43 || reordered.score !== 43 || reordered.right !== 80) return 2;
    const parent = {score: 11};
    const child = {left: 0, right: 19};
    Object.setPrototypeOf(child, parent);
    if (update(child, 1) !== 12 || !Object.hasOwn(child, "score") || parent.score !== 11) return 3;
    if (replace(child, "ok") !== "ok" || child.score !== "ok") return 4;
    if (setProto(child, null) !== null || Object.getPrototypeOf(child) !== null) return 5;
    const arr = [3, 5];
    if (shrink(arr) !== 1 || arr.length !== 1 || arr[0] !== 3) return 6;
    try { shrink("hi"); return 7; } catch (e) { if (e.name !== "TypeError") return 8; }
    try { replace(null, 3); return 9; } catch (e) { if (e.name !== "TypeError") return 10; }
    const many = {a: 1, b: 2, c: 3, d: 4, e: 5, f: 6, score: 7, h: 8};
    if ((many.score += 5) !== 12 || many.f !== 6) return 11;
    const nested = {left: {score: -10}, score: 3};
    if ((fit.score = nested.score += 4) !== 7 || fit.score !== 7 || nested.score !== 7 || nested.left.score !== -10) return 12;
    if (captured(reordered) !== 10 || reordered.score !== 10) return 13;
    try { changePi(globalThis.Math); return 14; } catch (e) { if (e.name !== "TypeError") return 15; }
    return 0;
}
