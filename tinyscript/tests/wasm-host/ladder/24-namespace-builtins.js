// Compiled builtins must read the program's namespace bindings, including across collection.
import * as orders from './24-namespace-builtins.js';

export let total = 42;
export let order = null;

export function main() {
    total += 1;
    order = { label: 'invoice', items: ['subscription'] };
    // A replacer forces the reentrant builtin, rather than the native serializer's fast path.
    const text = JSON.stringify(orders, (key, value) => value);
    return [text, orders.total, orders.order.label, orders.order.items[0]];
}
