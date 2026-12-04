import type { Order, Status } from "./types.ts";
import { type Purchase } from "./shapes.ts";
export type { Status };
export interface Line { sku: string; quantity: number }
export function total(order: Order): number { return order.total; }
export function isPaid(status: Status | string): status is Status { return status === "paid"; }
export function first(lines: readonly Line[]): Line | undefined { return lines[0]; }
export function weight(bytes: Uint8Array): number { return bytes.length; }
export const fallback: Purchase["id"] = "none";
export type * from "./types.ts";
export type * as Kinds from "./types.ts";
