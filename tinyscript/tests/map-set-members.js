// Map and Set members whose callbacks or set-like arguments run guest code, and their accessors.
function setLike(values, size) {
    const backing = new Set(values);
    return { size: size === undefined ? backing.size : size, has: (value) => backing.has(value), keys: () => backing.values() };
}

function list(set) {
    let out = "";
    set.forEach((value) => { out += "" + value + ","; });
    return out;
}

export function main() {
    const map = new Map([["a", 1], ["b", 2]]);
    let seen = "";
    map.forEach(function (value, key, owner) {
        seen += key + value + (owner === map) + (this === map ? "!" : "") + ";";
        if (key === "a") { map.delete("b"); map.set("c", 3); }
    }, map);
    if (seen !== "a1true!;c3true!;") { return 1; }
    if (map.getOrInsert("a", 9) !== 1 || map.getOrInsert(-0, "zero") !== "zero" || !Object.is([...map.keys()][2], 0)) { return 2; }
    let calls = 0;
    if (map.getOrInsertComputed("a", () => { calls++; }) !== 1 || calls !== 0) { return 3; }
    const computed = map.getOrInsertComputed("d", (key) => { map.set(key, "inner"); return key + "!"; });
    if (computed !== "d!" || map.get("d") !== "d!") { return 4; }
    try { map.getOrInsertComputed("e", 1); return 5; } catch (error) { if (!(error instanceof TypeError) || map.has("e")) { return 6; } }
    try { Map.prototype.forEach.call(new Set(), () => {}); return 7; } catch (error) { if (!(error instanceof TypeError)) { return 8; } }

    const set = new Set([1, 2, 3]);
    let total = 0;
    set.forEach((value, key, owner) => { total += value * 10 + key + (owner === set ? 100 : 0); if (value === 1) set.add(4); });
    if (total !== 4 * 100 + 11 * (1 + 2 + 3 + 4)) { return 9; }
    if (list(set.union(setLike([5, -0, 1]))) !== "1,2,3,4,5,0,") { return 10; }
    if (list(set.intersection(setLike([4, 2, 9], 9))) !== "2,4,") { return 11; }
    if (list(set.intersection(setLike([4, 2], 1))) !== "4,2,") { return 12; }
    if (list(set.difference(setLike([1, 3]))) !== "2,4,") { return 13; }
    if (list(set.difference(setLike([1, 3], 9))) !== "2,4,") { return 14; }
    if (list(set.symmetricDifference(setLike([3, 8]))) !== "1,2,4,8,") { return 15; }
    if (!set.isSubsetOf(setLike([1, 2, 3, 4, 5])) || set.isSubsetOf(setLike([1, 2, 3]))) { return 16; }
    if (!set.isSupersetOf(setLike([2, 4])) || set.isSupersetOf(setLike([2, 6]))) { return 17; }
    if (!set.isDisjointFrom(setLike([7, 8])) || set.isDisjointFrom(setLike([7, 3], 9))) { return 18; }
    if (!new Set([1]).isSubsetOf(new Set([1, 2])) || new Set([1, 2]).union(new Set([2, 3])).size !== 3) { return 19; }
    const notANumber = setLike([]); notANumber.size = NaN;
    try { set.union(notANumber); return 20; } catch (error) { if (!(error instanceof TypeError)) { return 21; } }
    try { set.union(setLike([], -1)); return 22; } catch (error) { if (!(error instanceof RangeError)) { return 23; } }
    let closed = 0;
    const endless = { size: 1, has: () => false, keys: () => ({ next: () => ({ done: false, value: 2 }), return: () => { closed++; return {}; } }) };
    if (set.isDisjointFrom(endless) || closed !== 1) { return 24; }
    const sparse = new Set([5, "x", 1, 2, 3]), other = new Set([3, 9, "x", 7, 5]);
    sparse.delete(1); other.delete(9);
    if (list(sparse.intersection(other)) !== "5,x,3," || list(new Set([0, 1, 2, 3]).intersection(new Set([2, 0]))) !== "2,0,") { return 32; }
    if (list(sparse.symmetricDifference(other)) !== "2,7," || list(new Set([0, 1]).union(sparse)) !== "0,1,5,x,2,3,") { return 33; }
    if (list(sparse.difference(other)) !== "2," || !new Set([3, "x"]).isSubsetOf(other) || other.isSupersetOf(sparse) || sparse.isDisjointFrom(other)) { return 34; }
    // A dense Set (0 and 1) loses -0 read from a set-like as +0; a BigInt size is a TypeError.
    const minusZero = { size: 1, has: () => { throw new Error("not called"); }, keys: () => [-0].values() };
    if (list(new Set([0, 1]).difference(minusZero)) !== "1,") { return 35; }
    try { set.union({ size: 1n, has: () => false, keys: () => [].values() }); return 36; } catch (error) { if (!(error instanceof TypeError)) { return 36; } }
    // Own properties stay through the first entry, growth, and a dense table's change to a hashed one.
    const cart = new Map(), tags = new Set(), lines = new Set(), owners = new WeakMap();
    cart.label = "cart"; tags.label = "tags"; lines.label = "lines"; owners.label = "owners";
    cart.set("sku-7", 2);
    for (let i = 0; i < 20; i++) { cart.set(`sku-${i}`, i); tags.add(`t${i}`); }
    lines.add(0); lines.add(1); lines.add(9);
    owners.set({}, 1);
    if (cart.label !== "cart" || tags.label !== "tags" || lines.label !== "lines" || owners.label !== "owners") { return 37; }

    if (Set.prototype.keys !== Set.prototype.values) { return 25; }
    const size = Object.getOwnPropertyDescriptor(Map.prototype, "size");
    if (typeof size.get !== "function" || size.set !== undefined || size.enumerable || !size.configurable) { return 26; }
    if (size.get.name !== "get size" || size.get.call(map) !== map.size) { return 27; }
    try { size.get.call(set); return 28; } catch (error) { if (!(error instanceof TypeError)) { return 29; } }
    if (Object.getOwnPropertyDescriptor(Set.prototype, "size").get.call(set) !== 4) { return 30; }
    const species = Object.getOwnPropertyDescriptor(Map, Symbol.species);
    if (Map[Symbol.species] !== Map || Set[Symbol.species] !== Set || species.get.name !== "get [Symbol.species]") { return 31; }
    return 0;
}
