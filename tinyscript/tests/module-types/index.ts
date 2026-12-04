import type * as Types from "./types.ts";
import type Default from "./types.ts";
import { total, isPaid, first, weight, fallback, type Line, type Status } from "./orders.ts";
declare const host: { log(text: string): void };
declare function external(): number;
declare global { interface Window { orders: number } }
declare module "anything" { export const value: number; }
declare namespace Ambient { const value: number; }

function label(order: Types.Order, kind: "retail" | 1 | true): string {
    return kind + ":" + order.id;
}

export function main(): number {
    const order: Types.Order = { id: "A-7", total: 12 };
    const lines: ReadonlyArray<Line> = [{ sku: "pen", quantity: 2 }];
    const status: Status = "paid";
    const pick: (value: number) => string = (value) => String(value);
    if (total(order) !== 12 || !isPaid(status) || first(lines)?.sku !== "pen") return 1;
    if (weight([1, 2, 3] as unknown as Uint8Array) !== 3 || fallback !== "none") return 2;
    if (label(order, "retail") !== "retail:A-7" || pick(4) !== "4") return 3;
    console.log("orders " + order.id);
    return 0;
}
