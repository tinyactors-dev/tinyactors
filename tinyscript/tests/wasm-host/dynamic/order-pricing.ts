// An order pricing engine compiled ahead of time, whose tenants' pricing rules are JavaScript it
// loads from its host at run time (tinyscript:host's request of rules.load), so none of them exists
// when the engine is built. Each rule is compiled inside the engine and run on its orders:
//
// - its discount, a function body with closures, by tinyscript:compiler's compile;
// - its eligibility test by new Function, and its minimum order by eval;
// - its loyalty programme, a Script that sets a global, by tinyscript:compiler's evaluateScript;
// - its tax table in a ShadowRealm of its own, so what it does to its globals stays there.
//
// The engine loads v1, prices the orders, then reloads the tenant at v2 in the same instance and
// prices them again. A rule that does not compile, one that throws, and one that does not exist
// each end as an error the engine catches; it then prices the orders again.
import { request } from "tinyscript:host";
import { compile, evaluateScript } from "tinyscript:compiler";

type Line = { sku: string; category: string; quantity: number; cents: number };
type Order = { id: string; region: string; lines: Line[] };
type Source = { version: string; discount: string[]; eligible: string; minimum: string; loyalty: string[]; tax: string[] };
type Pricing = {
    version: string;
    discount: (order: Order, subtotal: number) => number;
    eligible: (line: Line) => boolean;
    minimum: number;
    tax: (region: string, cents: number) => number;
};
type Quote = { id: string; subtotal: number; discount: number; tax: number; total: number; points: number };

const currency = "EUR";
(globalThis as any).currency = currency;

const orders: Order[] = [
    { id: "ord-1001", region: "DE", lines: [
        { sku: "kettle", category: "kitchen", quantity: 1, cents: 8900 },
        { sku: "filter", category: "kitchen", quantity: 12, cents: 450 },
        { sku: "voucher", category: "gift-card", quantity: 1, cents: 5000 },
    ] },
    { id: "ord-1002", region: "FR", lines: [
        { sku: "scarf", category: "winter", quantity: 2, cents: 3900 },
        { sku: "gloves", category: "winter", quantity: 1, cents: 2400 },
    ] },
    { id: "ord-1003", region: "US", lines: [{ sku: "mug", category: "kitchen", quantity: 1, cents: 1200 }] },
];

// The tenant's rule at a version, compiled: the host's reply holds its source, nothing else does.
function load(version: string): Pricing {
    const source = request("rules.load", [version]) as Source | null;
    if (source === null) throw new ReferenceError(`no pricing rule ${version}`);
    const discount = compile("order, subtotal", source.discount.join("\n")) as Pricing["discount"];
    const eligible = new Function("line", `return ${source.eligible};`) as Pricing["eligible"];
    const minimum = eval(source.minimum) as number;
    evaluateScript(source.loyalty.join("\n"));
    const tax = new ShadowRealm().evaluate(source.tax.join("\n")) as Pricing["tax"];
    return { version: source.version, discount, eligible, minimum, tax };
}

function price(pricing: Pricing, order: Order): Quote {
    const lines = order.lines.filter((line) => pricing.eligible(line));
    const subtotal = lines.reduce((sum, line) => sum + line.quantity * line.cents, 0);
    if (subtotal < pricing.minimum) throw new RangeError(`${order.id} is below the minimum of ${pricing.minimum}`);
    const discount = pricing.discount(order, subtotal);
    const tax = pricing.tax(order.region, subtotal - discount);
    const total = subtotal - discount + tax;
    const points = ((globalThis as any).acmeLoyalty as (cents: number) => number)(total);
    return { id: order.id, subtotal, discount, tax, total, points };
}

// What a step ended with: the quotes, or the error's class and message.
function attempt(step: string, run: () => Quote[]): void {
    try {
        const quotes = run();
        console.log(`${step}: ${quotes.map((q) => `${q.id} ${q.subtotal}-${q.discount}+${q.tax}=${q.total} ${currency} (${q.points} points)`).join("; ")}`);
    } catch (error) {
        console.log(`${step}: ${(error as Error).name}: ${(error as Error).message}`);
    }
}

export function main() {
    let pricing = load("acme-v1");
    attempt(pricing.version, () => orders.map((order) => price(pricing, order)));
    // The tax rule's realm set its own currency and broke its own Array.prototype.map.
    const isolated = (globalThis as any).currency === currency && [1, 2].map((n) => n * 2).join() === "2,4";
    console.log(`isolated: ${isolated}`);

    // Hot reload: the same instance compiles the tenant's next version.
    pricing = load("acme-v2");
    attempt(pricing.version, () => orders.map((order) => price(pricing, order)));

    // Failures stay errors: a rule that does not parse, one that throws, one that is missing.
    attempt("acme-broken", () => { const broken = load("acme-broken"); return orders.map((order) => price(broken, order)); });
    const throwing = load("acme-throwing");
    attempt("acme-throwing discount", () => [price(throwing, orders[1])]);
    attempt("acme-throwing tax", () => [price(throwing, orders[2])]);
    attempt("acme-v9", () => { const missing = load("acme-v9"); return orders.map((order) => price(missing, order)); });

    // The engine still prices with v2 after them.
    const totals = orders.map((order) => price(pricing, order).total);
    return { version: pricing.version, totals, isolated };
}
