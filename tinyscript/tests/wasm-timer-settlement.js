// Run the existing timer and AbortSignal assertions unchanged, after a real top-level wait.
import { main as timers } from './timers.js';
import { main as abort } from './abort.js';
import { requestAsync } from 'tinyscript:host';

const opened = Date.now();
await new Promise((resolve) => setTimeout(resolve, 10));
if (Date.now() - opened < 9) throw new Error('catalog opened before its deadline');

export async function main() {
    return { timers: await timers(), abort: await abort() };
}

export async function rejected() {
    await new Promise((resolve) => setTimeout(resolve, 1));
    throw new Error('payment declined after its deadline');
}

export function pending() {
    return new Promise(() => {});
}

export function receipt() {
    return 'order settled';
}

export async function quoted() {
    return await requestAsync('catalog.price', ['sku-1']);
}
