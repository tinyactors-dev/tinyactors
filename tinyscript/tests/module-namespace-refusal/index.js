// A module namespace object as a prototype: a read from the object answers by its exports.
import * as invoices from "./invoices.js";

export function main() {
    const draft = Object.create(invoices);
    return draft.total;
}
