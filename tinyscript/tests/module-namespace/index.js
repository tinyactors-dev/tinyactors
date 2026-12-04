// Module namespace objects (d-namespace-object): [[Get]], [[HasProperty]], [[Set]],
// [[OwnPropertyKeys]] and [[GetOwnPropertyDescriptor]], live and in TDZ.
import * as orders from "./orders.js";
import * as again from "./orders.js";
import { audit, limit } from "./refunds.js";

export function main() {
    if (typeof orders !== "object" || orders !== again) return 1;
    if (orders.placed !== 0 || orders.currency !== "EUR" || orders.default !== "order-book") return 2;
    if (orders.place() !== 1 || orders.placed !== 1 || orders.count !== 1) return 3;
    if (orders.missing !== undefined || orders[Symbol.iterator] !== undefined) return 4;
    if (!("placed" in orders) || "missing" in orders || !(Symbol.toStringTag in orders)) return 5;
    if (orders[Symbol.toStringTag] !== "Module" || Object.prototype.toString.call(orders) !== "[object Module]") return 6;
    try { orders.placed = 5; return 7; } catch (error) { if (!(error instanceof TypeError)) return 7; }
    if (Reflect.set(orders, "placed", 5) || orders.placed !== 1) return 8;
    if (Reflect.ownKeys(orders).map(String).join() !== "count,currency,default,place,placed,Symbol(Symbol.toStringTag)") return 9;
    if (Object.keys(orders).join() !== "count,currency,default,place,placed") return 10;
    if (Object.getOwnPropertySymbols(orders).length !== 1 || Object.values(orders)[0] !== 1) return 11;
    const placed = Object.getOwnPropertyDescriptor(orders, "placed");
    if (placed.value !== 1 || !placed.writable || !placed.enumerable || placed.configurable) return 12;
    const tag = Object.getOwnPropertyDescriptor(orders, Symbol.toStringTag);
    if (tag.value !== "Module" || tag.writable || tag.enumerable || tag.configurable) return 13;
    if (Object.getOwnPropertyDescriptor(orders, "missing") !== undefined) return 14;
    if (!Object.hasOwn(orders, "currency") || Object.prototype.propertyIsEnumerable.call(orders, Symbol.toStringTag)) return 15;
    if (Object.getPrototypeOf(orders) !== null || Object.isExtensible(orders) || !Object.isSealed(orders) || Object.isFrozen(orders)) return 16;
    if (Reflect.setPrototypeOf(orders, {}) || !Reflect.setPrototypeOf(orders, null)) return 17;
    try { Object.freeze(orders); return 18; } catch (error) { if (!(error instanceof TypeError)) return 18; }
    try { delete orders.placed; return 19; } catch (error) { if (!(error instanceof TypeError)) return 19; }
    if (!Reflect.deleteProperty(orders, "missing")) return 20;
    try { String(orders); return 21; } catch (error) { if (!(error instanceof TypeError)) return 21; }
    let enumerated = "";
    for (const key in orders) enumerated += key + " ";
    if (enumerated !== "count currency default place placed ") return 22;
    if (new Map([[orders, "book"]]).get(again) !== "book") return 23;
    if (limit !== 500 || audit() !== "ReferenceError ReferenceError audit,limit true ReferenceError ReferenceError ReferenceError") return 24;
    // The generated namespace module's intrinsic is no name in a user's source.
    try { __namespace__(); return 25; } catch (error) { if (!(error instanceof ReferenceError)) return 25; }
    return 0;
}
