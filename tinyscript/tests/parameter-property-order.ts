// TypeScript parameter properties beside field initializers, defaults and a destructured parameter,
// in the order tsc's ES2022 emit (useDefineForClassFields) runs them under Node.
const log: string[] = [];
function note(s: string) { log.push(s); return s; }
class Base {
  early = note("base field early " + (this as any).total);
  constructor(public total: number, readonly label = note("base default")) {
    note("base body " + this.total + " " + Object.keys(this).join("|"));
  }
  late = (() => { const before: any = this; return note("base field late " + before.total); })();
}
class Refund extends Base {
  first = note("refund field " + (this as any).reason);
  constructor(private reason: string, total: number, { id, tags = [] }: { id: number; tags?: string[] }, protected amount = total * 2) {
    note("before super " + id + " " + tags.length);
    super(total);
    note("after super " + this.reason + " " + this.amount + " " + Object.keys(this).join("|"));
  }
  second = (() => { const before: any = this; return note("refund field2 " + before.reason); })();
}
const r = new Refund("late", 3, { id: 7 });
console.log(log.join("\n"));
console.log(Object.keys(r).join(","));
