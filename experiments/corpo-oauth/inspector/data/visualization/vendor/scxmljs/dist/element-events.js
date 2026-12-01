/**
 * Opt-in integration with the chart's own DOM: bubbling events on the source
 * elements (`elementEvents`) and live attributes for CSS (`reflect`).
 *
 * Both are off by default: one compiled model can be shared by many sessions,
 * and their events and attributes would collide on the same elements.
 */
const ATTRIBUTES = ["data-active", "data-enabled", "data-fired", "data-initial", "data-status"];
/**
 * Creates the event with the element's own realm, so it can be dispatched on
 * elements from other windows (iframes, happy-dom) as well as the page's.
 */
function makeEvent(target, type, fields) {
    const Ctor = target.ownerDocument?.defaultView?.Event ?? Event;
    const ev = new Ctor(type, { bubbles: true, composed: true });
    for (const [k, v] of Object.entries(fields))
        Object.defineProperty(ev, k, { value: v, enumerable: true });
    return ev;
}
export class ElementBridge {
    session;
    model;
    clock;
    events;
    reflect;
    firedMs;
    timers = new Map();
    constructor(session, model, clock, events, reflect) {
        this.session = session;
        this.model = model;
        this.clock = clock;
        this.events = events;
        this.reflect = reflect;
        this.firedMs = reflect ? (reflect.firedMs ?? 900) : 0;
    }
    /** Before the first microstep. */
    start() {
        if (!this.reflect)
            return;
        for (const s of this.model.states)
            for (const t of s.initial?.targets ?? [])
                t.element.setAttribute("data-initial", "");
        this.model.root.element.setAttribute("data-status", "running");
    }
    /** After each microstep, once the configuration is consistent. */
    microstep(transitions, exited, entered, event) {
        if (this.reflect) {
            for (const s of exited)
                s.element.removeAttribute("data-active");
            for (const s of entered)
                s.element.setAttribute("data-active", "");
            this.syncEnabled();
            for (const t of transitions)
                if (t.element)
                    this.fire(t.element);
        }
        if (!this.events)
            return;
        for (const s of exited)
            this.dispatch(s.element, "scxml:exit", { session: this.session, state: s, event });
        for (const t of transitions)
            if (t.element)
                this.dispatch(t.element, "scxml:transition", { session: this.session, transition: t, event });
        for (const s of entered)
            this.dispatch(s.element, "scxml:enter", { session: this.session, state: s, event });
    }
    /** The session terminated. The last configuration stays visible; nothing is enabled any more. */
    done(data) {
        if (this.reflect) {
            for (const s of this.model.states)
                for (const t of s.transitions)
                    t.element?.removeAttribute("data-enabled");
            this.model.root.element.setAttribute("data-status", "done");
        }
        if (this.events)
            this.dispatch(this.model.root.element, "scxml:done", { session: this.session, data });
    }
    /** Remove every attribute this session set (on dispose/cancel). */
    cleanup() {
        if (!this.reflect)
            return;
        for (const t of this.timers.values())
            this.clock.clearTimeout(t);
        this.timers.clear();
        const elements = new Set([this.model.root.element]);
        for (const s of this.model.states) {
            elements.add(s.element);
            for (const t of s.transitions)
                if (t.element)
                    elements.add(t.element);
        }
        for (const el of elements)
            for (const a of ATTRIBUTES)
                el.removeAttribute(a);
    }
    syncEnabled() {
        for (const s of this.model.states) {
            const on = this.session.isActiveNode(s);
            for (const t of s.transitions) {
                if (!t.element)
                    continue;
                if (on)
                    t.element.setAttribute("data-enabled", "");
                else
                    t.element.removeAttribute("data-enabled");
            }
        }
    }
    fire(el) {
        el.setAttribute("data-fired", "");
        const prev = this.timers.get(el);
        if (prev !== undefined)
            this.clock.clearTimeout(prev);
        this.timers.set(el, this.clock.setTimeout(() => {
            this.timers.delete(el);
            el.removeAttribute("data-fired");
        }, this.firedMs));
    }
    dispatch(target, type, fields) {
        try {
            target.dispatchEvent(makeEvent(target, type, fields));
        }
        catch (e) {
            // a host bug must never corrupt a step
            console.error(`scxml: error while dispatching ${type}:`, e);
        }
    }
}
//# sourceMappingURL=element-events.js.map