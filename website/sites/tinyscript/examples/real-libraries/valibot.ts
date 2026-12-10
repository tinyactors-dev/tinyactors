import * as v from "valibot";

const LineItem = v.object({
  sku: v.pipe(v.string(), v.minLength(3)),
  qty: v.pipe(v.number(), v.integer(), v.minValue(1)),
  unitCents: v.pipe(v.number(), v.integer(), v.minValue(0)),
});

const OrderSchema = v.object({
  id: v.pipe(v.string(), v.regex(/^ord_[0-9a-z]+$/)),
  currency: v.picklist(["USD", "EUR", "GBP"]),
  email: v.pipe(v.string(), v.email()),
  items: v.pipe(v.array(LineItem), v.minLength(1)),
  coupon: v.optional(v.string()),
});

const payloads = [
  { id: "ord_1001", currency: "USD", email: "ada@acme.dev", items: [{ sku: "SKU-001", qty: 2, unitCents: 1999 }, { sku: "SKU-009", qty: 1, unitCents: 4500 }] },
  { id: "ord_1002", currency: "EUR", email: "grace@acme.dev", items: [{ sku: "SKU-042", qty: 5, unitCents: 850 }], coupon: "SPRING10" },
  { id: "bad_id", currency: "USD", email: "not-an-email", items: [] },
  { id: "ord_1004", currency: "GBP", email: "linus@acme.dev", items: [{ sku: "SKU-100", qty: 3, unitCents: 1200 }] },
];

export function main(): number {
  let valid = 0, totalCents = 0, errors = 0;
  for (let i = 0; i < 100; i++) {
    const r = v.safeParse(OrderSchema, payloads[i & 3]);
    if (r.success) {
      valid++;
      for (const it of r.output.items) totalCents += it.qty * it.unitCents;
    } else {
      errors += r.issues.length;
    }
  }
  return valid * 1000000 + totalCents + errors;
}
