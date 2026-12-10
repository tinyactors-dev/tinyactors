import { z } from "zod";

const LineItem = z.object({
  sku: z.string().min(3),
  qty: z.number().int().positive(),
  unitCents: z.number().int().nonnegative(),
});

const OrderSchema = z.object({
  id: z.string().regex(/^ord_[0-9a-z]+$/),
  currency: z.enum(["USD", "EUR", "GBP"]),
  email: z.string().email(),
  items: z.array(LineItem).min(1),
  coupon: z.string().optional(),
});

const payloads = [
  { id: "ord_1001", currency: "USD", email: "ada@acme.dev", items: [{ sku: "SKU-001", qty: 2, unitCents: 1999 }, { sku: "SKU-009", qty: 1, unitCents: 4500 }] },
  { id: "ord_1002", currency: "EUR", email: "grace@acme.dev", items: [{ sku: "SKU-042", qty: 5, unitCents: 850 }], coupon: "SPRING10" },
  { id: "bad_id", currency: "USD", email: "not-an-email", items: [] },
  { id: "ord_1004", currency: "GBP", email: "linus@acme.dev", items: [{ sku: "SKU-100", qty: 3, unitCents: 1200 }] },
];

export function main(): number {
  let valid = 0;
  let totalCents = 0;
  let errors = 0;
  for (let i = 0; i < 100; i++) {
    const p = payloads[i & 3];
    const r = OrderSchema.safeParse(p);
    if (r.success) {
      valid++;
      for (const it of r.data.items) totalCents += it.qty * it.unitCents;
    } else {
      errors += r.error.issues.length;
    }
  }
  return valid * 1000000 + totalCents + errors;
}
