// A path with no case for a module namespace object yet refuses it by name (d-namespace-object).
import * as invoices from "./invoices.js";

export function main() {
    const draft = Object.create(invoices);
    return draft.total;
}
