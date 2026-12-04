function shaped() { return {first: 1, second: 2, third: 3, fourth: 4}; }
export function main() {
    const remove = Reflect.deleteProperty;
    const a = shaped(), b = shaped();
    if (a.second !== 2 || !delete a.second || Object.hasOwn(a, "second") || b.second !== 2) return 1;
    a.second = 22;
    const keys = Reflect.ownKeys(a);
    if (keys[0] !== "first" || keys[1] !== "third" || keys[2] !== "fourth" || keys[3] !== "second") return 2;
    const proto = {field: 2}, child = Object.create(proto);
    child.field = 4;
    if (child.field !== 4 || !remove(child, "field") || child.field !== 2 || !delete child.field || proto.field !== 2) return 3;
    if (!delete proto.field || child.field !== undefined) return 4;
    const list = [1,2,3], marker = Symbol("private");
    list[marker] = 9;
    if (!delete list[1] || list.length !== 3 || 1 in list || !delete (list[marker]) || marker in list) return 5;
    if (remove(list, "length") || !remove(list, 99)) return 6;
    try { delete list.length; return 7; } catch (e) { if (e.name !== "TypeError") return 8; }
    const box = Object("abc");
    if (remove(box, 0) || remove(box, "length") || !remove(box, 3) || box[0] !== "a") return 9;
    try { delete "abc"[1]; return 10; } catch (e) { if (e.name !== "TypeError") return 11; }
    let effects = 0;
    const tick = () => { effects += 1; return 1; };
    const nest = {value:{one:1, two:2}, method:tick};
    if (!delete (nest.value).one || !delete ((nest.value.two)) || !Object.hasOwn(nest,"value")) return 12;
    if (!delete nest.method() || effects !== 1 || nest.method !== tick) return 13;
    if (!delete (tick() + tick()) || effects !== 3) return 14;
    const item = {x: 4};
    if (!delete (item.x + 1) || item.x !== 4) return 15;
    if (!delete item[tick()] || effects !== 4) return 16;
    try { delete null[tick()]; return 17; } catch(e) { if (e.name !== "TypeError" || effects !== 5) return 18; }
    try { remove("abc",1); return 19; } catch(e) { if(e.name !== "TypeError") return 20; }
    Object.preventExtensions(a);
    if (!delete a.first || Object.hasOwn(a, "first")) return 21;
    try { a.first = 7; return 22; } catch(e) { if(e.name !== "TypeError") return 23; }
    const locked = /a/;
    if (remove(locked, "lastIndex")) return 24;
    const wider = {a:1,b:2,c:3,d:4,e:5,f:6,g:7,h:8,i:9,j:10,k:11,l:12,m:13,n:14};
    if (!delete wider.c || wider.h !== 8 || wider.n !== 14 || Object.keys(wider).length !== 13) return 25;
    try { delete Number.MAX_VALUE; return 26; } catch(e) { if(e.name !== "TypeError") return 27; }
    const pseudo = Object.create(Object.getPrototypeOf(locked));
    if (!delete pseudo.source) return 28;
    return 0;
}
