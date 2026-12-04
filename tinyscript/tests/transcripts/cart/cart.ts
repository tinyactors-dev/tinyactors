export type Line = {sku: string, quantity: number, unitPrice: number};
export type Catalog = (sku: string) => {price: number, name: string} | undefined;
export type Audit = {record: (event: string, detail: unknown) => void};

const discounts: Record<string, number> = {WELCOME10: 0.1, VIP25: 0.25};

export class Cart {
    lines: Line[] = [];
    discount = 0;
    readonly catalog: Catalog;
    readonly audit: Audit;

    constructor(catalog: Catalog, audit: Audit) {
        this.catalog = catalog;
        this.audit = audit;
    }

    add(sku: string, quantity: number): Line {
        if (!(quantity > 0)) throw new RangeError(`quantity must be positive, got ${quantity}`);
        const product = this.catalog(sku);
        if (product === undefined) throw new Error(`unknown sku ${sku}`);
        const existing = this.lines.find((line) => line.sku === sku);
        if (existing !== undefined) {
            existing.quantity += quantity;
            return existing;
        }
        const line = {sku: sku, quantity: quantity, unitPrice: product.price};
        this.lines.push(line);
        this.audit.record("cart.add", {sku: sku, quantity: quantity});
        return line;
    }

    apply(code: string): void {
        const rate = discounts[code];
        if (rate === undefined) throw new Error(`unknown discount code ${code}`);
        this.discount = rate;
        this.audit.record("cart.discount", code);
    }

    subtotal(): number {
        let sum = 0;
        for (const line of this.lines) sum += line.quantity * line.unitPrice;
        return sum;
    }

    total(): number {
        return Math.round(this.subtotal() * (1 - this.discount) * 100) / 100;
    }
}
