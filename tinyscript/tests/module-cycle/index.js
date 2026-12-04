import {early, first, saved, second, probe} from './dependency.js';
export var started = 3;
export const registry = {size: 1, connected: 1};
const stream = {value: 7, read(){ return this.value; }};
const getter = () => stream.read();
export const wrapped = getter() * 2 + registry.connected;
export function inspect() {
    try { return registry.size; } catch (e) { return e.name; }
}
export function main() {
    if (early !== 'ReferenceError' || first !== undefined || saved !== 'ReferenceError') return 1;
    if (second !== 'TypeError' || probe() !== 1 || started !== 3) return 2;
    if (wrapped !== 15 || getter() !== 7) return 3;
    return 0;
}
