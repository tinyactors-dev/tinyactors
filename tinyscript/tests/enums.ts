// TypeScript enums as tsc emits them: numeric members counting on from the previous one, string
// members, the reverse map for numeric members only, merged declarations, initializers naming
// earlier members and other enums, enums in functions and blocks, a const enum, whose member reads
// are its constants, and a declare enum, a value from elsewhere (here none: a ReferenceError). tests/cli.sh compares the output with tsc's under Node.
enum OrderState { Draft, Paid = 5, Shipped, Label = "x", Doubled = Paid * 2, Reset = 3 }
enum OrderState { Archived = 10, Purged }
enum Permission { None = 0, Read = 1 << 0, Write = 1 << 1, All = Read | Write, Negative = -1, Inverted = ~Read,
    Power = 2 ** 3, Half = 7 / 2, Remainder = -7 % 3, Unsigned = -1 >>> 28 }
enum Stock { "Out of stock" = "oos", ["In stock"] = 1, Reserved }
enum Refs { A = Permission.All, B = OrderState["Paid"], C = A + B }
const enum Priority { Low = 1, High = Low | 2, Name = "urgent" }
declare enum Region { North, South }
enum Uses { Top = Priority.High + 1 }
function local() {
    if (Date.now() > 0) {
        enum Local { A = 1, B }
        return [Local.A, Local[2], typeof Local].join();
    }
    return "";
}
function captured() {
    enum Fee { Base = 3 }
    const read = () => Fee.Base + Fee[3];
    return read();
}
function label(state: OrderState) { return OrderState[state]; }
console.log(JSON.stringify(OrderState), JSON.stringify(Permission), JSON.stringify(Stock), JSON.stringify(Refs));
console.log(OrderState[OrderState.Paid], OrderState.Label, Object.keys(OrderState).join(","), local(), captured());
let region = "";
try { region = String(Region.South); } catch (error) { region = (error as Error).name; }
console.log(Priority.Low, Priority.High, Priority["Name"], region, JSON.stringify(Uses), label(OrderState.Purged));
