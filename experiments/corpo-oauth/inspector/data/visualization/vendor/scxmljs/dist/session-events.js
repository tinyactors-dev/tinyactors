class SessionEvent extends Event {
    /** The session that dispatched the event. */
    session;
    constructor(type, session) {
        super(type);
        this.session = session;
    }
}
/** One microstep: transitions taken, states exited and entered (in exit / entry order). */
export class MicrostepEvent extends SessionEvent {
    /** The event being processed, or `undefined` for eventless transitions (and the initial step). */
    event;
    /** The transitions taken, in document order. */
    transitions;
    /** States exited, in exit order (innermost first). */
    exited;
    /** States entered, in entry order (outermost first). */
    entered;
    constructor(session, init) {
        super("microstep", session);
        this.event = init.event;
        this.transitions = init.transitions;
        this.exited = init.exited;
        this.entered = init.entered;
    }
}
/** The session is stable again (a macrostep finished); `event` is the external event that started it, if any. */
export class MacrostepEvent extends SessionEvent {
    /** The external event that started the macrostep; `undefined` for the initial one. */
    event;
    /** The active states, in document order. */
    configuration;
    constructor(session, init) {
        super("macrostep", session);
        this.event = init.event;
        this.configuration = init.configuration;
    }
}
/** `<log label expr>` */
export class LogEvent extends SessionEvent {
    /** The `label` attribute (empty when absent). */
    label;
    /** The value of `expr`, copied out of the data model (`undefined` when absent or empty). */
    value;
    constructor(session, init) {
        super("log", session);
        this.label = init.label;
        this.value = init.value;
    }
}
/**
 * The session raised an SCXML error (`kind`). The chart can react to it with
 * a transition on `error.*`; this event tells the host about it too.
 */
export class SCXMLErrorEvent extends SessionEvent {
    /** Which error event the session placed on its internal queue. */
    kind;
    /** What went wrong, for people (not a stable format). */
    message;
    /** The element whose evaluation failed, when known (for example the `<assign>`). */
    element;
    constructor(session, init) {
        super("error", session);
        this.kind = init.kind;
        this.message = init.message;
        this.element = init.element ?? null;
    }
}
/** A `<send>` was dispatched (after any delay) — to the SCXML processor or a custom one. */
export class SendEvent extends SessionEvent {
    /** What was sent: event, target, type, data and sendid. */
    message;
    constructor(session, init) {
        super("send", session);
        this.message = init.message;
    }
}
/** An `<invoke>` started. */
export class InvokeEvent extends SessionEvent {
    /** The invocation's id (the `id` attribute, or a generated `stateid.platformid`). */
    invokeid;
    /** The invoke type (for example the SCXML type URI or a custom invoker's name). */
    invokeType;
    /** The state whose `<invoke>` started it. */
    state;
    constructor(session, init) {
        super("invoke", session);
        this.invokeid = init.invokeid;
        this.invokeType = init.invokeType;
        this.state = init.state;
    }
}
/** An invoked SCXML child session was created (fires before it starts, so listeners see its first step). */
export class ChildSessionEvent extends SessionEvent {
    /** The invocation's id. */
    invokeid;
    /** The child session; add listeners now to see its first step. */
    child;
    constructor(session, init) {
        super("child", session);
        this.invokeid = init.invokeid;
        this.child = init.child;
    }
}
/** The session terminated; `data` is the top-level final state's donedata, if any. */
export class DoneEvent extends SessionEvent {
    /** The top-level final state's `<donedata>`, or `undefined` (always `undefined` after a cancel). */
    data;
    constructor(session, init) {
        super("done", session);
        this.data = init.data;
    }
}
//# sourceMappingURL=session-events.js.map