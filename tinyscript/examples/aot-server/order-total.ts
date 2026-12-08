// An order's total in cents: its quantity times the unit price, less a percentage discount,
// rounded to the cent. examples/aot-server/server.c calls it once per request.
export function total(quantity: number, unitPriceCents: number, discountPercent: number): number {
    const gross = quantity * unitPriceCents;
    return Math.round(gross - (gross * discountPercent) / 100);
}
