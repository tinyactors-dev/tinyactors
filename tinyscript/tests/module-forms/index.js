// Default, namespace and re-exported bindings, resolved as ResolveExport does.
import shopDefault, * as shop from "./shop.js";
import { place, placed, receipt, Order, state, maximum, ledger } from "./shop.js";
import discount from "./discount.js";
import Warehouse from "./warehouse.js";
import tax from "./tax.js";

export function main() {
    if (shopDefault !== 42 || shop.default !== 42) return 1;
    if (receipt(1) !== "receipt 1" || new Order().kind !== "order") return 2;
    if (state !== "open" || maximum !== 41 || shop.limit !== 41) return 3;
    place();
    // Live bindings: the import, the namespace and the nested namespace see the update.
    if (placed !== 1 || shop.placed !== 1 || ledger.placed !== 1) return 4;
    // currency is exported by both stars: ambiguous, so not in the namespace.
    if ("currency" in shop || ledger.currency !== "EUR") return 5;
    let keys = "";
    for (const key of Object.keys(shop)) keys += key + " ";
    if (keys !== "Order default ledger limit maximum place placed receipt state status ") return 6;
    if (Object.getPrototypeOf(shop) !== null || !Object.isSealed(shop) || Object.isExtensible(shop)) return 7;
    if (Object.prototype.toString.call(ledger) !== "[object Module]" || ledger !== shop.ledger) return 8;
    if (discount() !== 5 || discount.name !== "default") return 9;
    if (Warehouse.where() !== "warehouse" || Warehouse.name !== "default") return 10;
    if (tax(2) !== 6 || tax.name !== "default") return 11;
    return 0;
}
