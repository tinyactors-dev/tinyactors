// Linked code and a builtin nested within it share the program's namespace, not engine globals.
import * as orders from './namespace-linked.js';

export let total = 42;
export let order = null;

export function main() {
    total += 1;
    order = { label: 'invoice', items: ['subscription'] };
    const quote = new Function('ns', `
        const receipt = { label: ns.order.label };
        const total = ns.total;
        const text = JSON.stringify(ns, (key, value) => value);
        return [total, receipt.label, text, ns.order.items[0]];
    `);
    return quote(orders);
}
