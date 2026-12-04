import {inspect as probeLocal, registry, started} from './index.js';
export const early = probeLocal();
export const first = started;
export const saved = checkType();
export const second = change();
export function probe() { return probeLocal(); }
function checkType() {
    try { return typeof registry; } catch (e) { return e.name; }
}
function change() {
    try { registry = 5; } catch (e) { return e.name; }
    return '';
}
