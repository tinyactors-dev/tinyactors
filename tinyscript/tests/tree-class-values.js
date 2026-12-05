// A class as a field's value (15.7.10): evaluated by the initializer, an anonymous one named by the
// field's key before its static elements run; and a derived constructor's explicit returns, each
// checked as the implicit one is (10.2.2, [[Construct]] steps 10 to 12).
const key = "computed";
class Registry {
    Handler = class { handle() { return "handled"; } };
    Named = class Explicit {};
    static Kind = class { static label = this.name; kind() { return "kind"; } };
    [key] = class {};
    static [Symbol.iterator] = class {};
    #hidden = class {};
    hidden() { return this.#hidden; }
    Shadowed = class { static name() { return "own"; } };
    Base = class extends Array {};
}
class Account {}
class Checked extends Account {
    constructor(mode) {
        super();
        if (mode === 1) return 1;
        if (mode === 2) return null;
        if (mode === 3) return;
        if (mode === 4) return undefined;
        if (mode === 5) return new Account();
    }
}
class Unbound extends Account {
    constructor() { return undefined; }
}
function failure(construct, kind) {
    try { construct(); } catch (error) { return error.constructor === kind ? 0 : 1; }
    return 1;
}
export function main() {
    const registry = new Registry();
    const Handler = registry.Handler;
    if (new Handler().handle() !== "handled" || Handler.name !== "Handler") return 1;
    if (registry.Named.name !== "Explicit") return 2;
    const Kind = Registry.Kind;
    if (Kind.name !== "Kind" || Kind.label !== "Kind" || new Kind().kind() !== "kind") return 3;
    if (registry.computed.name !== "computed" || Registry[Symbol.iterator].name !== "[Symbol.iterator]") return 4;
    if (registry.hidden().name !== "#hidden" || registry.Shadowed.name() !== "own") return 5;
    const Base = registry.Base;
    if (Base.name !== "Base" || !(new Base() instanceof Array)) return 6;
    if (failure(() => new Checked(1), TypeError) || failure(() => new Checked(2), TypeError)) return 7;
    if (!(new Checked(3) instanceof Checked) || !(new Checked(4) instanceof Checked) || !(new Checked(0) instanceof Checked)) return 8;
    if (new Checked(5) instanceof Checked || !(new Checked(5) instanceof Account)) return 9;
    if (failure(() => new Unbound(), ReferenceError)) return 10;
    return 0;
}
