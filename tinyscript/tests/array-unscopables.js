export function main() {
    const u = Array.prototype[Symbol.unscopables];
    if (Object.getPrototypeOf(u) !== null) return 1;
    if (Object.keys(u).join() !== "at,copyWithin,entries,fill,find,findIndex,findLast,findLastIndex,flat,flatMap,includes,keys,toReversed,toSorted,toSpliced,values") return 2;
    if (u.flat !== true || u.map !== undefined) return 3;
    const d = Object.getOwnPropertyDescriptor(Array.prototype, Symbol.unscopables);
    if (d.writable || d.enumerable || !d.configurable) return 4;
    return 0;
}
