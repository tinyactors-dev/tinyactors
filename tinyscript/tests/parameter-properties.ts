// TypeScript parameter properties: defaults, readonly, private, a captured parameter, a derived class
// with code before super(), a setter they shadow, a class expression, field initializers, destructuring.
// The expected output is tsc's ES2022 emit (useDefineForClassFields) run under Node.
class Order {
  constructor(public id: string, private total = 10, protected readonly region: string = "eu", readonly tags?: string[]) {
    total = 99;
    console.log("body", this.id, this.total, this.region, this.tags, total);
  }
}
const order = new Order("o1");
console.log(Object.keys(order).join(), JSON.stringify(order));

class Captured {
  constructor(public amount: number) {
    const read = () => amount;
    amount = 3;
    console.log(this.amount, read());
  }
}
new Captured(1);

class Base { constructor(public kind: string) {} }
class Late extends Base {
  constructor(readonly flag: boolean) {
    const k = flag ? "a" : "b";
    super(k);
    console.log(this.kind, this.flag);
  }
}
new Late(false);

class Shadow {
  set price(v: number) { console.log("setter", v); }
  get price() { return -1; }
  constructor(public price: number) {}
}
const shadow = new Shadow(5);
console.log(shadow.price, Object.getOwnPropertyNames(shadow).join());

const Expr = class { constructor(public name = "anon") {} };
console.log(new Expr().name, new Expr("x").name);

class Fields {
  doubled = (this as any).base * 2;
  constructor(public base: number) {}
  later = (() => { const before: any = this; return before.base; })();
}
console.log(JSON.stringify(new Fields(4)));

class Defaults {
  constructor(public a: number, public b = a + 1, { c = b * 2 }: { c?: number } = {}, [d]: number[] = [7]) {
    console.log(a, b, c, d);
  }
}
console.log(JSON.stringify(new Defaults(1)));
