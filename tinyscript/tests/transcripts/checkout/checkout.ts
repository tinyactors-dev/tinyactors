// A checkout that reserves stock and charges a payment gateway, both asynchronous.
export type Gateway = {charge(amount: number): Promise<{id: string, amount: number}>};
export type Stock = {reserve(sku: string, quantity: number): Promise<boolean>};

export class Receipt {
    id: string;
    amount: number;

    constructor(id: string, amount: number) {
        this.id = id;
        this.amount = amount;
    }
}

export class Checkout {
    stock: Stock;
    gateway: Gateway;

    constructor(stock: Stock, gateway: Gateway) {
        this.stock = stock;
        this.gateway = gateway;
    }

    async pay(lines: {sku: string, quantity: number, price: number}[]) {
        let total = 0;
        for (const line of lines) {
            if (!(await this.stock.reserve(line.sku, line.quantity))) throw new Error("out of stock: " + line.sku);
            total += line.quantity * line.price;
        }
        const receipt = await this.gateway.charge(total);
        return {receipt: new Receipt(receipt.id, receipt.amount), total};
    }
}
