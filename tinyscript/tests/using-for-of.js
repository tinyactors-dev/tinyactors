// for (using x of e): each turn's value disposed of at the end of the turn, after the body's own
// resources, however the turn ends; a throw closes the iterator. Returns its log.
export function main() {
    let log = "";
    const res = (n) => ({ n, [Symbol.dispose]() { log += "d" + this.n; } });
    for (using x of [res(1), null, res(2)]) { log += "b" + (x ? x.n : "-"); }
    log += "|";
    for (using x of [res(3), res(4)]) { using y = res("y"); if (x.n === 3) continue; break; }
    log += "|";
    let closed = 0;
    const it = { [Symbol.iterator]() { let i = 0; return { next() { return { done: i > 2, value: res(i++) }; }, return() { closed++; return {}; } }; } };
    try { for (using x of it) { if (x.n === 1) throw new Error("t" + x.n); } } catch (e) { log += e.message + closed; }
    log += "|";
    try { for (using x of [1]) {} } catch (e) { log += e instanceof TypeError; }
    const fs = [];
    for (using x of [res(5), res(6)]) { fs.push(() => x.n); }
    log += "|" + fs[0]() + fs[1]();
    return log;
}
