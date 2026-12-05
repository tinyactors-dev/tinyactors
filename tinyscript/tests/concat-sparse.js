// concat over sparse arrays and array-likes copies every present element, own or inherited, at
// its place, and skips the gaps without visiting each absent position.
function describe(list) {
    const keys = [];
    for (let i = 0; i < list.length && i < 40; ++i) if (i in list) keys.push(i + "=" + list[i]);
    return list.length + ":" + keys.join(",");
}
export function main() {
    const holes = [];
    holes[3] = "a"; holes[17] = "b"; holes[30] = "c";
    let out = describe([0].concat(holes, 9));
    const parent = [];
    parent[5] = "p"; parent[100] = "far";
    const child = Object.create(parent);
    child[7] = "c"; child.length = 12; child[Symbol.isConcatSpreadable] = true;
    out += " " + describe([].concat(child));
    const shadow = [];
    shadow[2] = "own";
    Object.setPrototypeOf(shadow, Object.assign(Object.create(Array.prototype), {2: "inherited", 4: "up"}));
    shadow.length = 6;
    out += " " + describe([].concat(shadow));
    const wide = [];
    wide[2000000000] = "w";
    const big = ["x"].concat(wide, "y");
    out += " " + big.length + ":" + big[2000000001] + "," + big[2000000002] + "," + (1000 in big);
    const record = {length: 3000000000, 1: "r", 2999999999: "s", [Symbol.isConcatSpreadable]: true};
    const fromRecord = [].concat(record);
    out += " " + fromRecord.length + ":" + fromRecord[1] + "," + fromRecord[2999999999] + "," + (5 in fromRecord);
    console.log(out);
    return 0;
}
