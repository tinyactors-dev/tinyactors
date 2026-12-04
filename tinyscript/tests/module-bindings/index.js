import {count as seen, current, bus, bump, put} from './state.js';
const enabled = true;
let calls = 0;
function effect() { calls++; return 99; }
function shadow(seen) { return () => seen; }
export function main() {
    if (seen !== 0 || current !== undefined || typeof current !== 'undefined') return 1;
    const read = () => seen;
    if (bump() !== 1 || read() !== 1 || shadow(12)() !== 12 || seen !== 1) return 2;
    const record = {ready: enabled, topic: bus};
    put(record);
    if (current !== record || current.topic !== 'updates' || typeof seen !== 'number') return 3;
    try { seen = effect(); return 4; } catch (e) { if (e.name !== 'TypeError') return 5; }
    try { seen++; return 6; } catch (e) { if (e.name !== 'TypeError') return 7; }
    try { enabled += effect(); return 8; } catch (e) { if (e.name !== 'TypeError') return 9; }
    if (calls !== 2 || seen !== 1 || enabled !== true) return 10;
    return 0;
}
