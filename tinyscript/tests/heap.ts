function garbage(index:number) {
    const a = {name:"throwaway" + String(index)};
    const b = {a};
    a.peer = b;
}
function makeReader(label:string, baseline:number) {
    let count = baseline;
    return () => { count++; return label + String(count); };
}
function inspect(count:number, useClock:boolean) {
    const prefix = "first/" + String(count);
    const key = prefix + "/stream";
    const numbers = [17,21];
    const m = new Map();
    const id = BigInt("987654321098765432101234567890");
    m.set(id,numbers);
    m.set(prefix,id);
    m.set(key,Symbol.for(prefix));
    const proto = {offset:7};
    const link = Object.create(proto);
    link.self = link;
    link.events = m;
    const cursor = numbers.entries();
    const first = cursor.next();
    const read = makeReader(prefix,6);
    for (let i=0; i<count; i++) garbage(i);
    const now = useClock ? Date.now() : 0;
    if (link.self !== link || link.offset !== 7 || link.events !== m) return -1;
    if (m.get(prefix) !== id || m.get(key) !== Symbol.for(prefix)) return -2;
    if (first.done || first.value[1] !== 17) return -3;
    const second = cursor.next();
    if (second.done || second.value[1] !== 21) return -4;
    if (read() !== prefix+"7") return -5;
    return Number(m.get(id)[0]) + Number(m.get(id)[1]) + 7 + now;
}
export function* parked():number {
    const read = makeReader("part",0);
    yield 11;
    if (read() !== "part1") return -6;
    return inspect(2000,true);
}
export function main() { return inspect(25000,false); }

export function* taggedValues(): any {
    const read = () => String(12);
    yield read();
    return read();
}
