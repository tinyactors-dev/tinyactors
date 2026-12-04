const map = new Map([['connected', 1]]);
const set = new Set();
const weakMap = new WeakMap();
const weakSet = new WeakSet();
const weakRef = new WeakRef(map);

export function main() {
    const get = map.get;
    if (get.name !== 'get' || get.length !== 1 || get !== new Map().get) return 1;
    if (get === weakMap.get || typeof set.get !== 'undefined') return 2;
    if (map['g' + 'et']('connected') !== 1 || map.size !== 1 || !('size' in map)) return 3;
    if (Object.hasOwn(map, 'get') || Object.hasOwn(map, 'size') || 'size' in weakMap) return 4;
    if (Reflect.apply(map.set, map, [set, map]) !== map || Reflect.apply(get, map, [set]) !== map) return 5;
    if (set.add(0) !== set || !set.has(-0) || set.size !== 1) return 6;
    if (!set['delete'](-0) || set.has(0) || set.clear() !== undefined) return 7;
    if (weakMap.set(set, map) !== weakMap || weakSet.add(set) !== weakSet) return 8;
    if (weakMap.get(set) !== map || !weakSet.has(set) || !weakSet.delete(set)) return 9;
    if (weakRef.deref() !== map || map.clear() !== undefined || map.size !== 0) return 10;
    try { Reflect.apply(get, set, ['connected']); return 11; } catch (e) { if (e.name !== 'TypeError') return 12; }
    try { weakMap.set(1, {}); return 13; } catch (e) { if (e.name !== 'TypeError') return 14; }
    try { get(); return 15; } catch (e) { if (e.name !== 'TypeError') return 16; }
    return 0;
}
