export function main() {
    const join = Array.prototype.join;
    if (join.length !== 1 || join.name !== "join" || Array.prototype.toString.length !== 0) return 1;
    if ([1, 2, 3].join() !== "1,2,3" || [1, 2, 3].join("-") !== "1-2-3" || [1, 2].join(undefined) !== "1,2") return 2;
    if ([null, undefined, , "x"].join() !== ",,,x" || [].join() !== "" || [[1, 2], [3]].join(";") !== "1,2;3") return 3;
    if ([1.5, true, -0].join(" ") !== "1.5 true 0" || [1, 2].join(7) !== "17" + "2") return 4;
    const record = {length: 3, 0: "a", 2: "c"};
    if (join.call(record, "+") !== "a++c" || join.call("abc", ".") !== "a.b.c" || join.call(5) !== "") return 5;
    Array.prototype[1] = "inherited";
    if ([0, , 2].join() !== "0,inherited,2") return 6;
    delete Array.prototype[1];
    const long = [];
    for (let i = 0; i < 300; ++i) long.push(i % 10);
    const text = long.join("");
    if (text.length !== 300 || text.slice(0, 12) !== "012345678901") return 7;
    if ([1, [2, [3]]].toString() !== "1,2,3" || String([4, 5]) !== "4,5") return 8;
    if (Array.prototype.toString.call({join: 1}) !== "[object Object]") return 9;
    if (Array.prototype.toString.call({join}) !== "") return 10;
    try { [Symbol()].join(); return 11; } catch (e) { if (e.name !== "TypeError") return 12; }
    try { join.call(null); return 13; } catch (e) { if (e.name !== "TypeError") return 14; }
    return 0;
}
