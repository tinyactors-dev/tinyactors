function discard(map: WeakMap<object, any>, set: WeakSet<object>, n: number) {
    const key = {n};
    if (map.has(key) || set.has(key)) return false;
    const value = {key};
    map.set(key, value);
    set.add(key);
    return true;
}
function link(map: WeakMap<object, any>, key: object, steps: number) {
    let next: any = key;
    for (let i=0; i<steps; i++) {
        const node = {i};
        map.set(next, node);
        next = node;
    }
}
export function main() {
    const head = {};
    const map = new WeakMap<object, any>([[head, 0]]);
    const set = new WeakSet<object>([head, head]);
    const sym = Symbol("id");
    const global = Symbol.for("id");
    if (map.get(head) !== 0 || !set.has(head) || map.get(global) !== undefined || set.has(global)) return 1;
    if (map.set(sym, 19) !== map || set.add(sym) !== set || map.get(sym) !== 19) return 2;
    if (!set.delete(sym) || set.delete(sym) || map.delete(global) || set.has(null) || map.get() !== undefined) return 3;
    if (String(map) !== "[object WeakMap]" || typeof set !== "object" || Reflect.ownKeys(map).length !== 0) return 4;
    map.set(Symbol.iterator, 7);
    function fixed() { return 1; }
    map.set(fixed, 22);
    const keep = () => 11;
    map.set(keep, set);
    map.set(map, map);
    link(map, head, 12);
    for (let i=0; i<12000; i++) if (!discard(map,set,i)) return 5;
    let node: any = head;
    for (let i=0; i<12; i++) {
        node = map.get(node);
        if (!node || node.i !== i) return 6;
    }
    if (map.get(sym) !== 19 || map.get(Symbol.iterator) !== 7 || map.get(fixed) !== 22) return 7;
    if (map.get(keep) !== set || map.get(map) !== map || !set.has(head)) return 8;
    const emptyMap = new WeakMap(null);
    const emptySet = new WeakSet(null);
    if (emptyMap.has(head) || emptySet.has(head)) return 9;
    emptySet.add(Symbol.iterator);
    if (!emptySet.has(Symbol.iterator)) return 10;
    try { emptyMap.set(global, 1); return 11; } catch (e) { if (e.name !== "TypeError") return 12; }
    try { emptySet.add(global); return 13; } catch (e) { if (e.name !== "TypeError") return 14; }
    const held = {};
    if (emptyMap.getOrInsert(held, 1) !== 1 || emptyMap.getOrInsert(held, 2) !== 1 || emptyMap.get(held) !== 1) return 15;
    try { emptyMap.getOrInsert(global, 1); return 16; } catch (e) { if (e.name !== "TypeError") return 17; }
    const computed = {};
    let calls = 0;
    if (emptyMap.getOrInsertComputed(held, () => { calls++; return 3; }) !== 1 || calls !== 0) return 18;
    const value = emptyMap.getOrInsertComputed(computed, (key: object) => { emptyMap.set(key, "inner"); return key === computed ? "outer" : "?"; });
    if (value !== "outer" || emptyMap.get(computed) !== "outer") return 19;
    try { emptyMap.getOrInsertComputed(global, () => { calls++; }); return 20; } catch (e) { if (e.name !== "TypeError" || calls !== 0) return 21; }
    return 0;
}

function reverseLinks(map: WeakMap<object, any>, head: object) {
    const nodes = [head];
    for (let i=1; i<=20; i++) nodes.push({i});
    for (let i=19; i>=0; i--) map.set(nodes[i], nodes[i+1]);
}
function leaveCycles(map: WeakMap<object, any>, set: WeakSet<object>) {
    for (let i=0; i<80; i++) discard(map, set, i);
}
export function* parked():number {
    const head = {};
    const map = new WeakMap();
    const set = new WeakSet();
    reverseLinks(map, head);
    leaveCycles(map, set);
    yield 11;
    let node: any = head;
    for (let i=1; i<=20; i++) {
        node = map.get(node);
        if (!node || node.i !== i) return -1;
    }
    return 20;
}
