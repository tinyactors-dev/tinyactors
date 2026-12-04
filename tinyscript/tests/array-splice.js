export function main() {
    const a = [1, 2, 3, 4, 5];
    const s = a.slice(1, -1);
    if (s.join() !== "2,3,4" || a.slice().length !== 5 || a.slice(-2).join() !== "4,5" || a.slice(4, 2).length !== 0) return 1;
    const sparse = [1, , 3].slice(0);
    if (sparse.length !== 3 || Object.hasOwn(sparse, 1)) return 2;
    if (Array.prototype.slice.call({length: 2, 0: "a", 1: "b"}).join() !== "a,b" || Array.prototype.slice.call("xyz", 1).join() !== "y,z") return 3;
    const b = [1, 2, 3, 4, 5];
    const removed = b.splice(1, 2, "x", "y", "z");
    if (removed.join() !== "2,3" || b.join() !== "1,x,y,z,4,5") return 4;
    if (b.splice(-2).join() !== "4,5" || b.join() !== "1,x,y,z") return 5;
    if (b.splice(1, 0, "w").length !== 0 || b.join() !== "1,w,x,y,z" || b.splice().length !== 0) return 6;
    if (b.splice(0, 1.9).join() !== "1" || b.splice(undefined, undefined).length !== 0) return 7;
    const rec = {length: 4, 0: "a", 1: "b", 2: "c", 3: "d"};
    const taken = Array.prototype.splice.call(rec, 1, 2, "B");
    if (taken.join() !== "b,c" || rec.length !== 3 || rec[1] !== "B" || rec[2] !== "d" || Object.hasOwn(rec, 3)) return 8;
    const t = [1, 2, 3];
    const copy = t.toSpliced(1, 1, "a", "b");
    if (copy.join() !== "1,a,b,3" || t.join() !== "1,2,3" || [1, , 3].toSpliced(0, 0).hasOwnProperty(1) !== true) return 9;
    if ([1, [2, [3, [4]]]].flat().length !== 3 || [1, [2, [3, [4]]]].flat(Infinity).join() !== "1,2,3,4") return 10;
    if ([[1], , [2]].flat().join() !== "1,2" || [[1]].flat(0)[0][0] !== 1 || [[[1]]].flat(-1).length !== 1) return 11;
    if (Array.prototype.slice.length !== 2 || Array.prototype.splice.length !== 2 ||
        Array.prototype.flat.length !== 0 || Array.prototype.toSpliced.length !== 2) return 12;
    return 0;
}
