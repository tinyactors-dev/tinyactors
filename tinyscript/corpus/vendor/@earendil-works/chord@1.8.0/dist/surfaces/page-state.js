// Page state (decision "Tutorial gaps" (1), refining "Slice 11, P4"): values a client host keeps for its UI by key,
// beside its plugins, so a component of a reloaded plugin (a new function, which React or a terminal scope mounts
// anew) finds what it had: a half-typed message, a scroll position. Same-host values of any kind, never on the wire;
// gone with the host (a page reload, a terminal's new base bundle). `usePageState` and `TuiScope.pageState` read it.
/** Each client host's page state by key, kept as long as the host. */
const PAGE_STATES = new WeakMap();
/** The page state of `host` at `key`: what was kept there, or `initial` when the key is new. */
export function pageState(host, key, initial) {
    let states = PAGE_STATES.get(host);
    if (states === undefined) {
        states = new Map();
        PAGE_STATES.set(host, states);
    }
    let state = states.get(key);
    if (state === undefined) {
        state = keptValue(initial);
        states.set(key, state);
    }
    // A key is the app's: whoever names it names its type too.
    return state;
}
/** A value with its subscribers. */
function keptValue(initial) {
    let value = initial;
    const subscribers = new Set();
    return {
        read: () => value,
        set: (next) => {
            if (next === value)
                return;
            value = next;
            for (const changed of subscribers)
                changed();
        },
        subscribe: (changed) => {
            subscribers.add(changed);
            return () => {
                subscribers.delete(changed);
            };
        },
    };
}
//# sourceMappingURL=page-state.js.map