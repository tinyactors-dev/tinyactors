// An arrow in a derived constructor calls super(): its constructor's parent, new.target and fields.
class Account {
    constructor(owner) { this.owner = owner; this.kind = new.target.name; }
}
class Savings extends Account {
    rate = 2;
    constructor(owner) {
        const open = () => () => super(owner + "!");
        open()();
        this.doubled = this.rate * 2;
    }
}
class Joint extends Account {
    constructor() {
        const open = () => super("both");
        const peek = () => this;
        let early = "none";
        try { peek(); } catch (error) { early = error.constructor.name; }
        open();
        let twice = "none";
        try { open(); } catch (error) { twice = error.constructor.name; }
        this.checks = early + "," + twice + "," + (peek() === this);
    }
}
export function main() {
    const savings = new Savings("ana");
    if (savings.owner !== "ana!" || savings.kind !== "Savings" || savings.rate !== 2 || savings.doubled !== 4) return 1;
    const joint = new Joint();
    if (joint.owner !== "both" || joint.checks !== "ReferenceError,ReferenceError,true") return 2;
    return 0;
}
