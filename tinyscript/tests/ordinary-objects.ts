function lookup(record: any, key: any) { return record[key]; }
function field(record: any) { return record.status; }
export function main() {
    const parent = Object.create(null);
    const child = Object.create(parent);
    if (Object.getPrototypeOf(parent) !== null || Object.getPrototypeOf(child) !== parent || !child || typeof child !== "object") return 1;
    parent.status = "pending";
    if (field(child) !== "pending" || Object.hasOwn(child,"status") || !("status" in child)) return 2;
    child.status = "done";
    if (parent.status !== "pending" || !Object.hasOwn(child,"status") || lookup(child,"status") !== "done") return 3;
    const secret = Symbol("id");
    parent[secret] = 9n; parent["length"] = 6;
    if (child[secret] !== 9n || child.length !== 6 || (Symbol("id") in child)) return 4;
    child["__proto__"] = "plain data"; if (child.__proto__ !== "plain data" || Object.getPrototypeOf(child) !== parent) return 5;
    const fork = Object.create(null);
    if (Object.setPrototypeOf(child,fork) !== child || (secret in child) || child.status !== "done") return 6;
    fork[0] = "k"; fork["1"] = child;
    const m = new Map([Object.create(fork)]);
    if (m.get("k") !== child) return 7;
    const distinct = new Set([fork, child, parent, child]);
    if (distinct.size !== 3 || !distinct.has(child) || distinct.has(Object.create(fork))) return 8;
    const a = []; if (!Object.hasOwn(a,"length") || Object.hasOwn(a,1)) return 9;
    let layer: any = child;
    for (let i=0; i<100; i++) layer = Object.create(layer);
    if (field(layer) !== "done" || Object.hasOwn(layer,"status")) return 10;
    const policy = Object.create(null);
    const session = Object.create(policy);
    for (let step = 0; step < 6; step++) {
        if (step === 1) policy.delay = 30;
        if (step === 2) policy.delay = 60;
        if (step === 3) Object.setPrototypeOf(session, null);
        if (step === 4) session.delay = 15;
        if (step === 5) Object.setPrototypeOf(session, policy);
        const expected = step === 0 || step === 3 ? undefined : step === 1 ? 30 : step === 2 ? 60 : 15;
        if (session.delay !== expected) return 11;
    }
    const small = {9: "last", 1: "first"};
    if (Object.keys(small)[0] !== "1" || Object.values(small)[1] !== "last") return 12;
    const named = {["long" + "Name"]: 1, longName: 2};
    const symbol = Symbol("private");
    named[symbol] = child;
    if (Reflect.ownKeys(named).length !== 2 || named.longName !== 2) return 13;
    named.extra = 3;
    const ordered = Reflect.ownKeys(named);
    if (ordered[0] !== "longName" || ordered[1] !== "extra" || ordered[2] !== symbol || named[symbol] !== child) return 14;
    const derived = {"\u005f_proto__": named, extra: 4};
    if (Object.getPrototypeOf(derived) !== named || derived.longName !== 2 || derived.extra !== 4) return 15;
    return 0;
}
