// React bindings (slice 11 §3, decision "Slice 11, P7"; p2's `useObject`, `useReadable`, `useRegistry`): a host in
// context, references held for a component's life, watchables read with `useSyncExternalStore`, a reference read
// while it is live (`useLive`), event members subscribed while mounted, page state kept for the host's life, and a plugin's messages
// in the host's language. A component unmounted by a reload has not left (design §21): its releases are plain
// releases, presence is the app's. A component of a reloaded plugin is a new function and remounts, its `useState`
// starting over; what must survive is page state (decision "Tutorial gaps" (1)).
// No components, no styling.
import { createContext, createElement, useContext, useEffect, useLayoutEffect, useMemo, useRef, useState, useSyncExternalStore, } from "react";
import { BACKGROUND_CONTEXT, withAbortSignal } from "../context/index.js";
import { canonicalJson } from "../data/principal.js";
import { hostLanguage } from "../surfaces/index.js";
import { liveGrant } from "../surfaces/live.js";
import { pageState } from "../surfaces/page-state.js";
import { watchStore } from "./stores.js";
/** The host components use, given by `HostProvider`. */
const HostContext = createContext(undefined);
/** Gives `host` to the components below. */
export function HostProvider(props) {
    // Components hold for the app's principal type: the context keeps it as the host was given.
    return createElement(HostContext.Provider, { value: props.host }, props.children);
}
/** The host `HostProvider` gives; throws outside one. */
export function useHost() {
    const host = useContext(HostContext);
    if (host === undefined)
        throw new Error("useHost: no HostProvider above this component");
    return host;
}
/**
 * A reference to `Type` with `params`, held while the component is mounted and released when it unmounts or its params
 * change (compared by value); `undefined` before its first hold (the first render).
 */
export function useHold(Type, params) {
    const host = useHost();
    const key = canonicalJson(params, BACKGROUND_CONTEXT);
    const [held, setHeld] = useState(undefined);
    // biome-ignore lint/correctness/useExhaustiveDependencies: `key` is `params` by value: an inline object must not re-hold.
    useEffect(() => {
        const ref = host.hold(Type, params, BACKGROUND_CONTEXT);
        setHeld({ key, ref });
        return () => ref.release();
    }, [host, Type, key]);
    return held !== undefined && held.key === key ? held.ref : undefined;
}
/** The current value of `watchable` (a state member, a derive), re-rendering on change; `undefined` while it has none. */
export function useWatch(watchable) {
    const store = useMemo(() => watchStore(watchable), [watchable]);
    return useSyncExternalStore(store.subscribe, store.snapshot, store.snapshot);
}
/**
 * Subscribes to event member `member` (a reference's, decision "Events: fire-and-forget members") while the component
 * is mounted: each event calls the latest `listener` (a new function per render does not subscribe again); nothing
 * without a member. Events re-render nothing by themselves: the listener decides.
 */
export function useEvents(member, listener) {
    const latest = useRef(listener);
    // At the commit (a layout effect, not a passive one): an event delivered between a render's commit and its passive
    // effects (the event flush is a microtask) already calls that render's listener.
    useLayoutEffect(() => {
        latest.current = listener;
    });
    useEffect(() => {
        if (member === undefined)
            return;
        const abort = new AbortController();
        // Rejected only once released or aborted: nothing to follow then.
        member.on((event) => latest.current(event), withAbortSignal(abort.signal, BACKGROUND_CONTEXT)).catch(() => { });
        return () => abort.abort();
    }, [member]);
}
/**
 * Registry `R`'s composed value on the component's host, re-rendering on change; `undefined` until it is usable, and
 * with no registry to read (`R` undefined). A value read for another registry or host is never this one's: a component
 * whose `R` changes sees `undefined` until the new one's value is usable, never the old one's.
 */
export function useRegistry(R) {
    const host = useHost();
    const [read, setRead] = useState(undefined);
    useEffect(() => {
        if (R === undefined)
            return;
        const abort = new AbortController();
        host.registry(R, withAbortSignal(abort.signal, BACKGROUND_CONTEXT)).then((value) => setRead({ host, R, value }), () => { });
        return () => abort.abort();
    }, [host, R]);
    return useWatch(read !== undefined && read.R === R && read.host === host ? read.value : undefined);
}
/** The state of `ref` (loading, live, failed, ended), re-rendering on change; `undefined` without a reference. */
export function useRefState(ref) {
    return useWatch(ref?.state);
}
/**
 * `ref` while it is live, and while it loads again after it last settled live (a rebind, a link drop: the tools stay
 * up, calls park); else `undefined` (no reference, its first load, failed or denied, ended). Re-renders when that or
 * its `granted` changes (slice 15 §1.5), so grantable members come and go in the same render. `useRefState` says why
 * there is none. True of the render that read it, not across an `await`.
 */
export function useLive(ref) {
    const store = useMemo(() => watchStore(ref?.state), [ref]);
    // The snapshot is the grant, not the state: live with one grant, then live with another, is one `live` to React
    // when the loading between them was never rendered.
    const snapshot = () => liveGrant(ref);
    const granted = useSyncExternalStore(store.subscribe, snapshot, snapshot);
    return granted === undefined ? undefined : ref;
}
/**
 * A value the page keeps under `key` for its host's life, not the component's, with its setter (`useState`'s pair): a
 * component remounted by a plugin reload, a new function, finds what it had; a new key starts at `initial`. Any value
 * (it never crosses a link); gone with the page.
 */
export function usePageState(key, initial) {
    const state = pageState(useHost(), key, initial);
    return [useSyncExternalStore(state.subscribe, state.read, state.read), state.set];
}
/**
 * `messages` in the language of the component's host (the user's pick, else the device's, matched against the
 * catalogs), with its locale; re-renders when the locale or a translation changes. Before the host follows a language
 * (`startPage` does), `t` renders the first catalog and `locale` is `undefined`.
 */
export function useMessages(messages) {
    const state = hostLanguage(useHost());
    const language = useSyncExternalStore(state.subscribe, state.read, state.read);
    return useMemo(() => ({ t: messages.in(language), locale: language?.locale }), [messages, language]);
}
//# sourceMappingURL=hooks.js.map