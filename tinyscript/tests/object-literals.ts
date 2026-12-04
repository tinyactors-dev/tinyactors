function envelope(id: number) { return { id, event: { type: "open", tags: ["retry"] } }; }
export function main() {
    const tag = Symbol("tag");
    const parent = {timeout: 30};
    const name = ["before"];
    const child = { __proto__: parent, [tag]: false, [name]: name.push("after"), timeout: 60, 1: "one", "status": "ok", };
    if (Object.getPrototypeOf(parent) !== Object.prototype || Object.getPrototypeOf(Object.prototype) !== null) return 1;
    if (Object.getPrototypeOf(child) !== parent || child.timeout !== 60 || child[tag] !== false || child["before"] !== 2 || child["before,after"] !== undefined) return 2;
    if (child[1] !== "one" || child.status !== "ok" || Object.hasOwn(child,"__proto__")) return 3;
    const packet = envelope(4);
    if (packet.id !== 4 || packet.event.type !== "open" || packet.event.tags[0] !== "retry") return 4;
    const __proto__ = "key";
    const own = {__proto__, ["__proto__"]: 8, };
    if (own.__proto__ !== 8 || !Object.hasOwn(own,"__proto__") || Object.getPrototypeOf(own) !== Object.prototype) return 5;
    const n = { "__pr\u006fto__": null, repeated: 1, repeated: 2 };
    if (Object.getPrototypeOf(n) !== null || n.repeated !== 2 || !Object.hasOwn(n,"repeated")) return 6;
    const nested = [{ k: true ? {a: 1} : {} }, { k: 3 }];
    if (nested[0].k.a !== 1 || nested[1].k !== 3 || {} === {}) return 7;
    return 0;
}
