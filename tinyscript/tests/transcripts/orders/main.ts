import {request} from "tinyscript:host";

type Order = {id: string, total: number, currency: string};
type Page = {rows: Order[], next: string | null};

function page(cursor: string | null): Page {
    return request("orders.list", [{status: "open", cursor: cursor, limit: 2n}]) as Page;
}

export function main(): number {
    const started = Date.now();
    let cursor: string | null = null;
    let total = 0;
    let count = 0;
    do {
        const result = page(cursor);
        for (const order of result.rows) {
            console.log(`${order.id} ${order.total.toFixed(2)} ${order.currency}`);
            total += order.total;
            count += 1;
        }
        cursor = result.next;
    } while (cursor !== null);
    const receipt = request("ledger.append", ["open-orders", {count: count, total: total}, true]) as {entry: number};
    console.log(`ledger entry ${receipt.entry} after ${Date.now() - started} ms, batch ${Math.floor(Math.random() * 1000)}`);
    return total;
}
