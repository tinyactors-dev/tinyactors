/**
 * Explorer view-model: everything the explorer shows, computed as plain data
 * from compiled models and live sessions. No DOM, no rendering — so it is
 * testable, and any renderer (this prototype, a React one…) can use it.
 *
 *   System  — machines (the root session and its invoked children, recursively),
 *             external services (I/O processors), and who talks to whom.
 *   Tree    — the state hierarchy of one machine, flattened to visible rows.
 *   Focus   — one compound state: its children, the transitions between them
 *             (merged per pair), and "doors" in and out of the focus.
 *   Events  — what the machine accepts right now, scoped to the focus.
 *
 * Everything is built for large charts: lists are flattened / grouped so a UI
 * can window or collapse them, and nothing is O(n²) in the chart size.
 */
import { realClock } from "../clock.js";
import { nameMatch, SCXML_IOPROCESSOR } from "../events.js";
import { isAtomic, isCompound, isDescendant } from "../model.js";
// ───────────────────────────────── helpers ─────────────────────────────────
/** Is `s` the state `ancestor` or inside it? */
export function within(s, ancestor) {
    return s === ancestor || isDescendant(s, ancestor);
}
/** The child of `focus` that contains `s` (or undefined if `s` is not strictly inside `focus`). */
export function childContaining(focus, s) {
    let n = s;
    while (n && n.parent !== focus)
        n = n.parent;
    return n ?? undefined;
}
/** A display label: anonymous states get a readable stand-in. */
export function label(s) {
    if (s.kind === "scxml")
        return s.element.getAttribute("name") || "machine";
    return s.generatedId ? `(${s.kind})` : s.id;
}
/** Ancestors from the root down to `s` (inclusive), for breadcrumbs. */
export function pathTo(s) {
    const out = [];
    for (let n = s; n; n = n.parent)
        out.unshift(n);
    return out;
}
/** How many states are nested inside `s`, at any depth. */
export function descendantCount(s) {
    let n = 0;
    const walk = (x) => {
        for (const c of x.children) {
            n++;
            walk(c);
        }
    };
    walk(s);
    return n;
}
/** States that can be a focus: the root, compound states and parallel states. */
export function isContainer(s) {
    return s.kind === "scxml" || s.kind === "parallel" || isCompound(s);
}
/**
 * Tracks the whole system of one root session: invoked children (recursively,
 * as they appear), external services, and message traffic between them.
 * Fires "change" (debounced to one per task) whenever something changes.
 * Timestamps come from the session clock, so "recent" stays right when a
 * PlaybackClock is paused, stepped or sped up.
 */
export class SystemTracker extends EventTarget {
    root;
    /** Macrosteps taken by any machine in the system (for stepping). */
    stepCount = 0;
    /** What the most recent macrostep of any machine did. */
    lastStep;
    /** Every machine seen so far, by session id (terminated ones stay, with status `done`). */
    machines = new Map();
    /** The external services, by type URI. */
    services = new Map();
    /** Links by `from→to` key. */
    links = new Map();
    byAlias = new Map();
    /** The time source for traffic timestamps. */
    clock;
    pending = false;
    stops = [];
    /**
     * @param root the root session; children are tracked as they're invoked
     * @param processors the I/O processors the session was created with
     */
    constructor(
    /** The root session. */
    root, processors = [], opts = {}) {
        super();
        this.root = root;
        this.clock = opts.clock ?? root.clock ?? realClock;
        for (const p of processors) {
            const info = { key: p.type, label: p.aliases?.[0] ?? p.type, processor: p };
            this.services.set(p.type, info);
            for (const k of [p.type, ...(p.aliases ?? [])])
                this.byAlias.set(k, info);
        }
        this.track(root, 0);
    }
    /** Stop listening to every tracked session. */
    dispose() {
        for (const s of this.stops)
            s();
        this.stops = [];
    }
    /** Machines in invoke-tree order (parents before children). */
    machineList() {
        const out = [];
        const walk = (parentKey) => {
            for (const m of this.machines.values()) {
                if (m.parentKey !== parentKey)
                    continue;
                out.push(m);
                walk(m.key);
            }
        };
        walk(undefined);
        return out;
    }
    /** Did messages flow over this link within the last `windowMs` of session time? */
    isHot(link, windowMs = 1500) {
        return link.lastAt > 0 && this.clock.now() - link.lastAt < windowMs;
    }
    /** Links touching a node, busiest first. */
    linksOf(key) {
        return [...this.links.values()].filter((l) => l.from === key || l.to === key).sort((a, b) => total(b) - total(a));
    }
    track(session, depth, parentKey, invokeid, invokedFrom) {
        const key = session.sessionId;
        const info = {
            key,
            session,
            name: session.model.name || "machine",
            depth,
            parentKey,
            invokeid,
            invokedFrom,
            status: session.status,
            activeLeaves: [],
        };
        this.machines.set(key, info);
        if (parentKey)
            this.link(parentKey, key, "invoke", invokeid ? `invoke ${invokeid}` : "invoke", false);
        this.declareSends(session);
        let moves = [];
        const onStep = (e) => {
            this.stepCount++;
            this.lastStep = { machine: info.name, event: e?.event?.name, moves };
            moves = [];
            refresh();
        };
        const refresh = () => {
            info.status = session.status;
            info.activeLeaves = session.configuration.filter(isAtomic).map(label);
            this.changed();
        };
        const onSend = (e) => {
            const m = e.message;
            if (m.type === SCXML_IOPROCESSOR) {
                if (m.target === "#_parent" && parentKey)
                    this.link(key, parentKey, "message", m.event, true);
                else if (m.target.startsWith("#_") && m.target !== "#_internal") {
                    const child = [...this.machines.values()].find((c) => c.parentKey === key && c.invokeid === m.target.slice(2));
                    if (child)
                        this.link(key, child.key, "message", m.event, true);
                }
            }
            else {
                const svc = this.byAlias.get(m.type);
                if (svc)
                    this.link(key, svc.key, "message", m.event, true);
            }
        };
        const onMicro = (e) => {
            for (const t of e.transitions)
                moves.push(`${label(t.source)} → ${t.targets.map(label).join(", ") || "↺"}`);
            const ev = e.event;
            if (!ev?.origintype || ev.origintype === SCXML_IOPROCESSOR)
                return;
            const svc = this.byAlias.get(ev.origintype);
            if (svc)
                this.link(svc.key, key, "message", ev.name, true);
        };
        const onChild = (e) => {
            const from = session.invocations.find((i) => i.invokeid === e.invokeid)?.state;
            this.track(e.child, depth + 1, key, e.invokeid, from ? label(from) : undefined);
        };
        session.addEventListener("macrostep", onStep);
        session.addEventListener("done", refresh);
        session.addEventListener("send", onSend);
        session.addEventListener("microstep", onMicro);
        session.addEventListener("child", onChild);
        this.stops.push(() => {
            session.removeEventListener("macrostep", onStep);
            session.removeEventListener("done", refresh);
            session.removeEventListener("send", onSend);
            session.removeEventListener("microstep", onMicro);
            session.removeEventListener("child", onChild);
        });
        // children that already exist (tracker attached late)
        for (const inv of session.invocations)
            if (inv.session && !this.machines.has(inv.session.sessionId))
                this.track(inv.session, depth + 1, key, inv.invokeid, label(inv.state));
        refresh();
    }
    /** Static knowledge: which services / parents a chart sends to, before anything happened. */
    declareSends(session) {
        const key = session.sessionId;
        for (const el of Array.from(session.model.root.element.getElementsByTagNameNS(session.model.ns, "send"))) {
            const type = el.getAttribute("type");
            const event = el.getAttribute("event") ?? "(dynamic)";
            if (type && type !== "scxml" && type !== SCXML_IOPROCESSOR) {
                const svc = this.byAlias.get(type);
                if (svc)
                    this.link(key, svc.key, "message", event, false);
            }
        }
    }
    link(from, to, kind, event, observed) {
        const id = `${from}→${to}`;
        let l = this.links.get(id);
        if (!l) {
            l = { from, to, kind, observed: new Map(), declared: new Set(), lastAt: 0 };
            this.links.set(id, l);
        }
        if (observed) {
            l.observed.set(event, (l.observed.get(event) ?? 0) + 1);
            l.lastAt = this.clock.now();
        }
        else
            l.declared.add(event);
        this.changed();
    }
    changed() {
        if (this.pending)
            return;
        this.pending = true;
        queueMicrotask(() => {
            this.pending = false;
            this.dispatchEvent(new Event("change"));
        });
    }
}
/** The number of messages observed on a link. */
export function total(l) {
    let n = 0;
    for (const c of l.observed.values())
        n += c;
    return n;
}
/** Flatten the hierarchy into the rows currently visible (for a windowed list). */
export function treeRows(model, opts) {
    const q = opts.filter?.trim().toLowerCase();
    const activePath = new Set();
    for (const s of model.states)
        if (opts.isActive(s))
            for (let n = s; n; n = n.parent)
                activePath.add(n);
    // with a filter: keep matches and their ancestors, force-expanded
    let keep;
    const matches = new Set();
    if (q) {
        keep = new Set();
        for (const s of model.states)
            if (s.kind !== "scxml" && s.kind !== "history" && s.id.toLowerCase().includes(q)) {
                matches.add(s);
                for (let n = s; n; n = n.parent)
                    keep.add(n);
            }
    }
    const rows = [];
    const walk = (s, depth) => {
        for (const c of s.children) {
            if (keep && !keep.has(c))
                continue;
            if (opts.activeOnly && !activePath.has(c) && !activePath.has(s))
                continue;
            const expandable = c.children.length > 0;
            const expanded = expandable && (keep ? true : opts.expanded.has(c));
            rows.push({
                node: c,
                depth,
                active: opts.isActive(c),
                onActivePath: activePath.has(c),
                expandable,
                expanded,
                childCount: c.children.length,
                match: matches.has(c),
            });
            if (expanded)
                walk(c, depth + 1);
        }
    };
    walk(model.root, 0);
    return rows;
}
/** The expansion that shows the active configuration and nothing else ("follow"). */
export function activeExpansion(model, isActive) {
    const out = new Set();
    for (const s of model.states)
        if (isActive(s) && s.children.length)
            out.add(s);
    return out;
}
/**
 * One level of the chart around a container: its children, the transitions
 * between them (merged per pair of children, so the view never shows more
 * than one arrow between two boxes), and "doors" for transitions crossing
 * the boundary. Linear in the size of the chart.
 */
export function focusScope(model, focus, isActive) {
    const initial = new Set(focus.initial?.targets.map((t) => childContaining(focus, t) ?? t) ?? []);
    const summaries = new Map();
    for (const c of focus.children)
        summaries.set(c, {
            node: c,
            active: isActive(c),
            onActivePath: false,
            initial: initial.has(c),
            descendants: descendantCount(c),
            internal: 0,
            events: [],
            invokes: 0,
        });
    for (const s of model.states) {
        if (!isActive(s))
            continue;
        const c = childContaining(focus, s);
        if (c)
            summaries.get(c).onActivePath = true;
    }
    const edges = new Map();
    const exits = new Map();
    const entries = new Map();
    const frame = [];
    const eventSets = new Map();
    for (const s of model.states) {
        for (const t of s.transitions) {
            const srcInside = within(s, focus);
            const fromChild = s === focus ? undefined : childContaining(focus, s);
            if (srcInside) {
                const bucket = fromChild ? (eventSets.get(fromChild) ?? eventSets.set(fromChild, new Set()).get(fromChild)) : undefined;
                for (const e of t.events)
                    bucket?.add(e);
                if (!t.targets.length) {
                    if (fromChild)
                        summaries.get(fromChild).internal++;
                    else
                        frame.push(t);
                    continue;
                }
                for (const target of t.targets) {
                    if (within(target, focus) && target !== focus) {
                        const toChild = childContaining(focus, target);
                        if (!fromChild)
                            frame.push(t);
                        else if (toChild === fromChild)
                            summaries.get(fromChild).internal++;
                        else
                            addEdge(edges, fromChild, toChild, t);
                    }
                    else {
                        const door = exits.get(target) ??
                            exits.set(target, { other: target, child: fromChild ?? focus, transitions: [], events: [] }).get(target);
                        door.transitions.push(t);
                        for (const e of t.events.length ? t.events : ["ε"])
                            if (!door.events.includes(e))
                                door.events.push(e);
                    }
                }
            }
            else {
                for (const target of t.targets) {
                    if (!within(target, focus) || target === focus)
                        continue;
                    const toChild = childContaining(focus, target);
                    if (!toChild)
                        continue;
                    const key = `${s.id}→${toChild.id}`;
                    const door = entries.get(key) ?? entries.set(key, { other: s, child: toChild, transitions: [], events: [] }).get(key);
                    door.transitions.push(t);
                    for (const e of t.events.length ? t.events : ["ε"])
                        if (!door.events.includes(e))
                            door.events.push(e);
                }
            }
        }
    }
    for (const c of focus.children) {
        const sum = summaries.get(c);
        sum.events = [...(eventSets.get(c) ?? [])].sort();
        let inv = 0;
        const walk = (x) => {
            inv += x.invokes.length;
            for (const k of x.children)
                walk(k);
        };
        walk(c);
        sum.invokes = inv;
    }
    const byCount = (a, b) => b.transitions.length - a.transitions.length;
    return {
        focus,
        children: [...summaries.values()],
        edges: [...edges.values()],
        exits: [...exits.values()].sort(byCount),
        entries: [...entries.values()].sort(byCount),
        frame,
    };
}
function addEdge(edges, from, to, t) {
    const key = `${from.id}→${to.id}`;
    const e = edges.get(key) ?? edges.set(key, { from, to, transitions: [], events: [] }).get(key);
    e.transitions.push(t);
    for (const ev of t.events.length ? t.events : ["ε"])
        if (!e.events.includes(ev))
            e.events.push(ev);
}
/**
 * Where "follow" should look: the lowest container that holds every active
 * leaf. One active leaf → its parent; parallel regions → the parallel state,
 * whose lanes show all of them at once instead of jumping between regions.
 */
export function followTarget(configuration, current) {
    const leaves = configuration.filter(isAtomic);
    if (!leaves.length)
        return current;
    let lca = leaves[0].parent;
    while (lca && !leaves.every((l) => isDescendant(l, lca)))
        lca = lca.parent;
    return lca && isContainer(lca) ? lca : current;
}
/**
 * Events the machine accepts in its current configuration: descriptors on
 * transitions of active states (conditions are shown, not evaluated — that
 * could have side effects). Scoped relative to the focus:
 *   here      — the source is inside the focus
 *   inherited — the source is an ancestor of the focus (it applies here too)
 *   elsewhere — other active parts (e.g. parallel regions outside the focus)
 */
export function acceptedEvents(session, focus) {
    const byKey = new Map();
    const rank = { here: 0, inherited: 1, elsewhere: 2 };
    const active = session.configuration.sort((a, b) => b.depth - a.depth);
    for (const s of active) {
        const scope = within(s, focus) ? "here" : isDescendant(focus, s) ? "inherited" : "elsewhere";
        for (const t of s.transitions) {
            for (const d of t.events) {
                if (d.startsWith("done.") || d.startsWith("error."))
                    continue;
                const ev = byKey.get(d) ?? byKey.set(d, { descriptor: d, scope, transitions: [] }).get(d);
                if (rank[scope] < rank[ev.scope])
                    ev.scope = scope;
                ev.transitions.push({ transition: t, source: s, guarded: !!t.cond, targets: t.targets });
            }
        }
    }
    return [...byKey.values()].sort((a, b) => rank[a.scope] - rank[b.scope] || a.descriptor.localeCompare(b.descriptor));
}
/** Group by the first dotted token ("github.comment.*" → "github"), keeping order. */
export function groupEvents(events) {
    const groups = new Map();
    for (const e of events) {
        const prefix = e.descriptor.includes(".") ? e.descriptor.split(".")[0] : "·";
        (groups.get(prefix) ?? groups.set(prefix, { prefix, events: [] }).get(prefix)).events.push(e);
    }
    return [...groups.values()];
}
/** The concrete name to send for a descriptor ("github.comment.*" → "github.comment.done"; "*" → null). */
export function sendableName(descriptor) {
    if (descriptor === "*")
        return null;
    return descriptor.endsWith(".*") ? `${descriptor.slice(0, -2)}.done` : descriptor;
}
/** Would sending `name` be handled by some active state? (ignores conditions) */
export function wouldAccept(session, name) {
    return session.configuration.some((s) => s.transitions.some((t) => t.events.length && nameMatch(t.events, name)));
}
//# sourceMappingURL=viewmodel.js.map