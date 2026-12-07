// A module that reads its own bindings through its namespace object after the engine changed them:
// the namespace reads the runtime's copy of the module's globals, which must be current.
import * as checkout from './15-namespace.js';

export let status = 'open';
export let items = 0;

export function main() {
    status = 'paid';
    items += 3;
    return { status: checkout.status, items: checkout.items, keys: Object.keys(checkout) };
}
