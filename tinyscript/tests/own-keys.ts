export function main() {
    const s = Symbol("id"); const t = Symbol("id");
    const parent = {inherited: true};
    const r = {__proto__:parent, [t]:3, beta:0, 4294967295:7, 42:4, [s]:2, 1:9, "01":5, alpha:8};
    r.beta = 11;
    if (String(Object.keys(r)) !== "1,42,beta,4294967295,01,alpha") return 1;
    if (String(Object.values(r)) !== "9,4,11,7,5,8" || String(Object.entries(r)[2]) !== "beta,11") return 2;
    const all = Reflect.ownKeys(r);
    if (all.length !== 8 || all[6] !== t || all[7] !== s || Object.getOwnPropertySymbols(r)[0] !== t) return 3;
    const a = []; a.length = 4294967295; a[4294967294] = "last"; a[0] = undefined; a["tag"] = 5;
    a[s] = false;
    if (String(Object.getOwnPropertyNames(a)) !== "0,4294967294,length,tag" || Reflect.ownKeys(a)[4] !== s) return 4;
    if (String(Object.entries(a)) !== "0,,4294967294,last,tag,5" || a.length !== 4294967295) return 5;
    if (String(Object.keys("🐜")) !== "0,1" || String(Object.values("🐜")) !== "\ud83d,\udc1c") return 6;
    if (String(Object.getOwnPropertyNames("")) !== "length" || Object.keys(3n).length !== 0 || Object.keys(Symbol()).length !== 0) return 7;
    const first = [false].entries().next();
    if (String(Object.keys(first)) !== "value,done" || Object.values(first)[1] !== false) return 8;
    if (String(Reflect.ownKeys(Object.prototype.toString)) !== "length,name" || Object.keys(Object.prototype).length !== 0) return 9;
    Object.prototype.extra = "root";
    if (String(Object.keys(Object.prototype)) !== "extra" || Object.keys({}).length !== 0) return 10;
    const growth = Object.keys({a:1,b:2,c:3}); growth.push("d"); if (String(growth) !== "a,b,c,d") return 11;
    return 0;
}
