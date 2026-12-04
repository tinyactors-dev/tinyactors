function read(record: any, key: any) { return record[key]; }
function write(record: any, key: any, value: any) { return record[key] = value; }
function present(record: any, key: any) { return key in record; }
export function main() {
    const a = [];
    a["2"] = 3;
    a["02"] = 5;
    a["-0"] = 7;
    a[false] = 9;
    if (a.length !== 3 || a[2] !== 3 || read(a, "02") !== 5 || read(a, -0) !== undefined || read(a, "false") !== 9) return 1;
    const sym = Symbol("2");
    write(a,sym,11);
    if (!present(a,sym) || present(a,Symbol("2")) || a[sym] !== 11 || !present(a,2n) || present(a,"0x2")) return 2;
    a["NaN"] = 13; a[Infinity] = 17; a[1e-7] = 19; a["1000000000000000100"] = 23;
    if (a[NaN] !== 13 || a["Infinity"] !== 17 || a["1e-7"] !== 19 || a[1000000000000000128] !== 23) return 3;
    if (write(a,"length","1") !== "1" || read(a,"length") !== 1 || present(a,2) || !present(a,"length") || !present(a,sym)) return 4;
    a[["tag",1]] = undefined;
    if (!present(a,"tag,1") || present(a,"tag,2")) return 5;
    if (new Set(a).size !== 1 || !new Set(a).has(undefined)) return 6;
    a["💡"] = 29; a["\ud800"] = 31;
    if (read(a,"💡") !== 29 || read(a,"\ud800") !== 31 || read(a,"\ufffd") !== undefined) return 7;
    return 0;
}
