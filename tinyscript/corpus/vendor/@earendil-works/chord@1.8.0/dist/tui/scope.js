// `TuiScope` (slice 11 §4, decision "Slice 11, P9"; p2's `TuiScope`): a terminal component's Chord resources, the
// counterpart of the React bindings for terminal UI libraries. It holds references, follows watchables and registries,
// calls one `changed` callback (the app's redraw) on every change, reads a reference while it is live, subscribes to
// event members, and releases everything at `dispose`. Its page state
// is the host's, shared by every scope (React's `usePageState`): a scope opened again after a plugin reload finds it.
// Its messages render in the host's language, and a change of the locale or a translation redraws. A reader can show
// an optimistic value while a call is pending (React's `useOptimistic`).
// References wait and rebind by themselves (no retry loop, unlike p2's); no terminal library dependency.
import { BACKGROUND_CONTEXT, withAbortSignal } from "../context/index.js";
import { hostLanguage } from "../surfaces/index.js";
import { liveGrant } from "../surfaces/live.js";
import { pageState } from "../surfaces/page-state.js";
/** A component's scope: what it holds and follows, until `dispose`. */
export class TuiScope {
    #host;
    #changed;
    #abort = new AbortController();
    #releases = [];
    /**
     * The reference states it follows: one watch each, however often `hold` and `live` ask. Weak: a reference released
     * by its own holder is not kept by a scope that read it.
     */
    #states = new WeakSet();
    constructor(host, changed) {
        this.#host = host;
        this.#changed = changed;
    }
    /** A reference to `Type` with `params`, held until `dispose`; its state changes call `changed`. */
    hold(Type, params) {
        const held = this.#host.hold(Type, params, this.#context());
        this.#releases.push(() => held.release());
        this.#follow(held.state);
        return held;
    }
    /**
     * A reader of `ref` as React's `useLive` returns it (`liveGrant`); `ref`'s state is followed until `dispose`, so a
     * rebind (another `granted`, slice 15 §1.5) calls `changed`. True of the redraw that read it, not across an `await`.
     */
    live(ref) {
        this.#follow(ref.state);
        return () => (liveGrant(ref) === undefined ? undefined : ref);
    }
    /**
     * Follows `source` (a member, a derive, `ref.state`) until `dispose`: its changes call `changed`. Returns a reader of
     * its current value (`undefined` while it has none: nothing throws in a redraw).
     */
    watch(source) {
        source.watch(this.#context()).then((watch) => {
            watch.start(async () => {
                if (!this.#abort.signal.aborted)
                    this.#changed();
            });
            // The value it acquired may be newer than what was drawn (a reference bound since): draw it.
            if (!this.#abort.signal.aborted)
                this.#changed();
        }, 
        // Disposed (or the source ended) before the watch started: nothing to follow.
        () => { });
        return () => {
            try {
                return source.value;
            }
            catch {
                return undefined;
            }
        };
    }
    /**
     * Subscribes `listener` to event member `member` (a reference's, decision "Events: fire-and-forget members") until
     * `dispose`. Events call `listener` only, never `changed`: the listener decides what redraws.
     */
    on(member, listener) {
        // Rejected only once released or disposed: nothing to follow then.
        member.on(listener, this.#context()).catch(() => { });
    }
    /** Registry `R`'s composed value, followed until `dispose`; a reader, `undefined` until it is usable. */
    registry(R) {
        let read = () => undefined;
        this.#host.registry(R, this.#context()).then((value) => {
            read = this.watch(value);
            if (!this.#abort.signal.aborted)
                this.#changed();
        }, () => { });
        return () => read();
    }
    optimistic(read, 
    // Without `reduce` the first overload makes the action a `T`: the last one is the value.
    reduce = (_current, action) => action) {
        // Kept until every call settled, as React keeps the updates of transitions still in flight.
        let actions = [];
        let pending = 0;
        const redraw = () => {
            if (!this.#abort.signal.aborted)
                this.#changed();
        };
        const settled = () => {
            if (--pending === 0)
                actions = [];
            redraw();
        };
        const add = (action, call) => {
            actions = [...actions, action];
            pending++;
            // Its caller handles a rejection of `call`; this only follows it.
            call.then(settled, settled);
            redraw();
            return call;
        };
        // The value shown is computed again only when `read`'s value or the actions changed: a redraw reading it often
        // gets the same value (by identity) until then.
        let last;
        const shown = () => {
            const base = read();
            if (pending === 0)
                return base;
            if (last?.base !== base || last.actions !== actions)
                last = { base, actions, value: actions.reduce(reduce, base) };
            return last.value;
        };
        return [shown, add, () => pending > 0];
    }
    /**
     * The host's page state at `key`, kept for the terminal's life, not the scope's (a new key starts at `initial`); its
     * changes call `changed` until `dispose`.
     */
    pageState(key, initial) {
        const state = pageState(this.#host, key, initial);
        // A closure of its own: two scopes may share one `changed`, and subscribers are a set of functions.
        this.#releases.push(state.subscribe(() => this.#changed()));
        return state;
    }
    /**
     * `messages` in the host's language as it is at each call (the first catalog before the host follows one); a change
     * of the locale or a translation calls `changed` until `dispose`.
     */
    messages(messages) {
        const language = hostLanguage(this.#host);
        this.#releases.push(language.subscribe(() => this.#changed()));
        let bound;
        const current = () => {
            const now = language.read();
            // A translator's overloads are one function's, keyed by the catalog's shape: called here as that function.
            if (bound === undefined || bound.language !== now) {
                bound = { language: now, t: messages.in(now) };
            }
            return bound.t;
        };
        const t = Object.assign((key, ...args) => current()(key, ...args), {
            render: (message) => current().render(message),
        });
        return t;
    }
    /** Follows the reference state `state` until `dispose`, once. */
    #follow(state) {
        if (this.#states.has(state))
            return;
        this.#states.add(state);
        this.watch(state);
    }
    /** Releases every reference and ends every watch; `changed` is not called after it. */
    dispose() {
        this.#abort.abort();
        for (const release of this.#releases.splice(0))
            release();
    }
    /** The context of the scope's work: aborted at `dispose`. */
    #context() {
        return withAbortSignal(this.#abort.signal, BACKGROUND_CONTEXT);
    }
}
//# sourceMappingURL=scope.js.map