// Class fields and static blocks lowered from the tree: instance and static fields, their
// initializers' this, the order they run in, a derived class's fields after super(), and the name
// a field gives an anonymous function.
export function main() {
    let created = 0;
    let order = "";
    class Ticket {
        status = "open";
        priority;
        id = ++created;
        notes = this.status + "!";
        static count = 0;
        static label = "ticket";
        static { Ticket.count = 10; this.ready = true; order += "block,"; }
        static after = (order += "after");
        constructor(subject) { this.subject = subject; }
        describe() { return this.subject + ":" + this.status; }
    }
    if (order !== "block,after" || Ticket.after !== order) return 1;
    const first = new Ticket("login");
    if (first.status !== "open" || first.priority !== undefined || first.id !== 1) return 2;
    if (first.notes !== "open!" || first.describe() !== "login:open") return 3;
    let keys = "";
    for (const key in first) keys += key + ",";
    if (keys !== "status,priority,id,notes,subject,") return 4;
    if (Ticket.count !== 10 || Ticket.label !== "ticket" || Ticket.ready !== true) return 5;
    if (new Ticket("refund").id !== 2) return 6;
    class Urgent extends Ticket {
        level = "high";
        constructor(subject) { super(subject); this.copy = this.level; }
    }
    const urgent = new Urgent("outage");
    if (urgent.level !== "high" || urgent.copy !== "high" || urgent.status !== "open" || urgent.id !== 3) return 7;
    class Quiet extends Ticket { muted = true; }
    const quiet = new Quiet("spam");
    if (quiet.muted !== true || quiet.subject !== "spam") return 8;
    class Handlers {
        named = function () { return 1; };
        arrow = () => 2;
        wrapped = (0, () => 3);
        static shared = () => 4;
    }
    const handlers = new Handlers();
    if (handlers.named.name !== "named" || handlers.arrow.name !== "arrow" || handlers.wrapped.name !== "") return 9;
    if (handlers.named() !== 1 || handlers.arrow() !== 2 || handlers.wrapped() !== 3) return 10;
    if (Handlers.shared.name !== "shared" || Handlers.shared() !== 4) return 11;
    return 0;
}
