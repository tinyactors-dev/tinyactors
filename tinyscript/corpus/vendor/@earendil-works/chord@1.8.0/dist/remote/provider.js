// The provider side of one origin on a link (§3, §22, W1; decision "Relay flow control per origin"): the holds the
// peer sent for that origin, served here or relayed, by their ids; the calls on them, at most this side's N at once
// (none on a trusted link), relayed ones waiting for their upstream link's window; the window: at most K
// unacknowledged `bound` and `state` messages of this host's own, with what waits meanwhile (a call's answer sends the
// waiting state first, past the window), and the sender of every message in flight, so each `ack` reaches the host
// that sent its message; and events (decision "Events: fire-and-forget members"), with a window of their own: at most `eventWindow`
// of this host's `event` messages unacknowledged (a full window drops a flush's events) and a FIFO of tickets naming
// each message's sender. A served call's method runs under the call's carrier (slice 9).
import { withAbortSignal } from "../context/index.js";
import { ChordError, isChordError } from "../data/index.js";
import { asChordError, stackless } from "../data/internal.js";
import { asRemoteOldWork, revoked, } from "../host/internal.js";
import { DeflatedPart, errorFromWire, jsonPart, NO_FOLLOW_SET, oversized, parsePayload, payloadPart, wireError, } from "../link/internal.js";
import { appended, NO_ITEMS } from "../lists.js";
import { parentOf } from "../telemetry.js";
import { Hold } from "./hold.js";
import { endAll, RelayedCall } from "./relay.js";
/** This host's own message in flight, a sender and a ticket alike: shared. */
const LOCAL = { kind: "local" };
/**
 * At most this many of this host's own `bound` and `state` messages unacknowledged per origin; past it only the waiting
 * state a call's answer sends first.
 */
const WINDOW = 2;
/**
 * The provider side of one origin on a link. Ids are the origin's; a message naming an id this side does not know is
 * ignored (Q1), one reusing a live id is a protocol error, and so are more concurrent calls than this side announced.
 * This host's own `bound` and `state` messages go through the window: locally served holds wait while it is full
 * (their ops in their members' pending queues, their bindings for the next slot); a call's answer, its own or a
 * relayed one, sends the waiting state first. A relay forwards upstream messages at once (each upstream host keeps its
 * own window for the origin it sees), so a slow consumer stalls only its origin.
 */
export class ProviderSide {
    link;
    /** Whose work this side serves: 0 for the peer's own, a relay's number for one of its downstream links. */
    origin;
    #calls = new Map();
    #entries = new Map();
    /** The call window this side announced (`undefined`: none, on a trusted link). */
    #limit;
    /** The sender of each `bound` and `state` message in flight, in order: the consumer acknowledges in order. */
    #sent = [];
    /** This host's own messages in flight. */
    #inFlight = 0;
    /**
     * The served holds with a binding fence not acknowledged yet (design §22): each drops its fences as the `ack`s of
     * this host's own messages arrive. Only holds that rebind are ever in it, and only until their `bound` is
     * acknowledged.
     */
    #fenced = new Set();
    /** How many of this host's own `bound` and `state` messages it sent, and how many its consumer acknowledged. */
    #ownSent = 0;
    #ownAcked = 0;
    /** The holds the current batch touched, in order; its flush sends or queues them. */
    #touched = NO_ITEMS;
    /** Holds whose ops wait in their pending queues for a slot. */
    #waiting = new Set();
    /** Holds waiting for a slot to send their first binding. */
    #binding = new Set();
    /** The waiting bindings take the next slot: the last one went to waiting state while they waited. */
    #bindingTurn = false;
    /** Set once a hold of this origin is relayed. */
    #relay;
    /** When state began waiting for a slot (`performance.now()`), while some waits: `chord.backpressure.wait`. */
    #waitingSince;
    /** The event flush's entries for this origin's holds served here, until it sends them (`sendEvents`). */
    #events = NO_ITEMS;
    /** The sender of each `event` message of this origin in flight, in order: an event `ack` consumes the first ones. */
    #tickets = [];
    /** This host's own `event` messages in flight: at most the host's `eventWindow`. */
    #eventsInFlight = 0;
    /** The end of a batch that touched its holds (`#flush`): one function for every batch, no closure per batch. */
    #flushBatch = (context) => this.#flush(context);
    /** Whom the holds of a link other than the parent act for: the link's principal and the peer's incarnation. */
    #linkCaller;
    constructor(link, origin, limit) {
        this.link = link;
        this.origin = origin;
        this.#limit = limit;
    }
    /** Handles one message of this origin; a call whose arguments wait for an asynchronous inflate returns its promise. */
    message(message) {
        switch (message.kind) {
            case "hold":
                this.#hold(message);
                break;
            case "release":
                this.#release(message.hold);
                this.#settle();
                break;
            case "call":
                return this.#call(message);
            case "abort":
                this.#abort(message.call);
                this.#settle();
                break;
            case "retry":
                this.#entries.get(message.hold)?.retry(message);
                break;
            case "follow":
                this.#entries.get(message.hold)?.follow(message.members, message.n);
                break;
            case "ack":
                if (message.events === undefined)
                    this.#ack();
                else
                    this.#eventAck(message.events);
                this.#settle();
                break;
        }
    }
    /**
     * The link closed, or the origin did (`closed`): every hold is released (relayed ones by one `closed` to each
     * upstream link) and every call aborted.
     */
    closed() {
        const closing = this.link.host.closing;
        const entries = [...this.#entries.values()];
        this.#entries.clear();
        const closed = stackless({ code: "unavailable", message: "the link closed" });
        const relayed = [];
        for (const call of this.#calls.values()) {
            if (call.kind === "served")
                call.abort.abort(closed);
            else
                relayed.push(call);
        }
        this.#calls.clear();
        // Relayed calls end with their upstream windows (`unrelay` below): `closed` aborts them upstream.
        endAll(relayed);
        // While the host closes, it ends its objects itself.
        for (const entry of entries) {
            if (entry.kind === "served" && !closing)
                entry.release();
            else
                entry.drop();
        }
        // A batch or an event flush running later finds nothing of this side.
        this.#touched = NO_ITEMS;
        this.#events = NO_ITEMS;
        const relay = this.#relay;
        if (relay === undefined)
            return;
        this.link.host.relays.delete(relay.origin);
        for (const link of relay.links) {
            link.send({ kind: "closed", origin: relay.origin });
            link.consumer.unrelay(relay.origin);
        }
    }
    /** Sends `message` on the link with this origin. */
    send(message) {
        this.link.send(this.origin === 0 ? message : { ...message, origin: this.origin });
    }
    /**
     * Ends with `error` every hold of this origin that acts for a principal `revoked` names and holds nothing: served
     * here but unbound (before the publication, refused), or relayed and waiting for its route's link.
     */
    revokeUnbound(revoked, error) {
        for (const hold of [...this.#entries.values()]) {
            // A hold arriving on a link acts for a principal: the link's, or one its parent named.
            if (!revoked(hold.caller.principal))
                continue;
            if (hold.kind === "served" && hold.unbound)
                hold.end(error);
            else if (hold.kind === "relayed" && hold.waiting)
                hold.revoked(error);
        }
    }
    /** A pending hold turned out to be relayed: it takes the hold's place in the table. */
    relayed(hold) {
        this.#entries.set(hold.id, hold);
    }
    /** This origin's number on upstream links (one per host, never reused), with `link` as one it relays to. */
    relayTo(link) {
        let relay = this.#relay;
        if (relay === undefined) {
            relay = { origin: this.link.host.relayOrigin(this), links: new Set() };
            this.#relay = relay;
        }
        relay.links.add(link);
        return relay.origin;
    }
    /**
     * A message from upstream link `from` for this origin's relayed holds, forwarded with this origin: `bound` and
     * `state` join the window's senders (their `ack` goes back to `from`), a reply ends its call (after this host's own
     * waiting state: `reply`), `gone` forgets its hold. A hold's calls still waiting for the upstream window are rejected
     * before its `loading` (`unavailable`: they carry the old binding's method indexes; its forwarded ones are kept),
     * `failed` or `gone` (with that cause) is forwarded. A link answers only for what was relayed over it: an entry, a
     * notice or a reply naming a hold (or a call) this origin did not relay over `from` is dropped (Q1); a `bound` or
     * `state` left without entries is acknowledged to `from` at once. Parts travel unchecked and unparsed: the end that
     * parses a part checks it against its own link's limits.
     */
    forward(message, from) {
        const relay = this.#relay;
        if (relay === undefined || !relay.links.has(from))
            return;
        const { origin: _, ...forwarded } = message;
        switch (forwarded.kind) {
            case "bound":
            case "state": {
                const holds = this.#relayedOver(forwarded.holds, from);
                if (holds.length === 0) {
                    from.send({ kind: "ack", origin: relay.origin });
                    return;
                }
                const sender = forwarded.kind === "bound"
                    ? { kind: "bound", from, holds: holds.map(({ hold }) => hold) }
                    : { kind: "state", from };
                this.#sent.push(sender);
                // The entries of the message's own kind.
                this.send(holds === forwarded.holds ? forwarded : { ...forwarded, holds });
                return;
            }
            case "result":
            case "error": {
                const call = this.#calls.get(forwarded.call);
                if (call?.kind === "relayed" && call.hold.heldOn(from))
                    this.reply(forwarded.call, forwarded);
                return;
            }
            case "event": {
                // Forwarded at once, never dropped for congestion and never acknowledged here, also with no entry left: the
                // downstream's acks, in order, return each ticket to its sender.
                const events = this.#relayedOver(forwarded.events, from);
                this.#tickets.push({ kind: "relayed", from });
                // The entries of the message's own kind.
                this.send(events === forwarded.events ? forwarded : { ...forwarded, events });
                return;
            }
            case "gone": {
                const hold = this.#relayedHold(forwarded.hold, from);
                if (hold === undefined)
                    return;
                this.#rejectRelayed(hold, asChordError(errorFromWire(forwarded.error), `hold ${hold.id}`), "queued");
                hold.lost();
                this.send(forwarded);
                return;
            }
            case "failed":
            case "loading": {
                const hold = this.#relayedHold(forwarded.hold, from);
                if (hold === undefined)
                    return;
                const error = forwarded.kind === "failed"
                    ? this.#failure(hold, forwarded.cause)
                    : stackless({ code: "unavailable", message: `hold ${hold.id}: rebinding` });
                this.#rejectRelayed(hold, error, "queued");
                this.send(forwarded);
            }
        }
    }
    /**
     * What the calls of relayed hold `hold` still waiting for the upstream window are answered when upstream fails it
     * with `cause`: its error, `forbidden/revoked` for a denial (access withdrawn under a call that waits, as under
     * one in flight: slice 14 §2.3).
     */
    #failure(hold, cause) {
        const label = `hold ${hold.id}`;
        const error = asChordError(errorFromWire(cause.error), label);
        return cause.kind === "denied" ? revoked(label, error) : error;
    }
    /** An upstream link closed: nothing more is relayed to it, nor accepted from it. */
    unlinked(link) {
        this.#relay?.links.delete(link);
    }
    /**
     * The upstream link of relayed hold `hold` dropped with `error`: its calls fail, in flight or still waiting for the
     * upstream window (never resent), the hold goes loading downstream, and its path's next link holds it again.
     */
    upstreamDropped(hold, error) {
        this.#rejectRelayed(hold, error, "all");
        this.send({ kind: "loading", hold: hold.id });
    }
    /**
     * A route's admission holds relayed hold `hold` back with `cause` (slice 14 §2.3): its calls, in flight or waiting,
     * are answered with the cause's error (`forbidden/revoked` for a denial: access withdrawn under a running call), and
     * the hold is told `failed` with the cause.
     */
    withheld(hold, cause) {
        const { error } = cause;
        this.#rejectRelayed(hold, cause.kind === "denied" ? revoked(`hold ${hold.id}`, error) : error, "all");
        this.send({ kind: "failed", hold: hold.id, cause: { kind: cause.kind, error: wireError(error) } });
    }
    /**
     * Answers `error` to the calls of relayed hold `hold`: those still waiting for the upstream window (`queued`), or all
     * of them. The waiting ones leave their window before any slot is counted free, so a freed slot never forwards a call
     * being rejected.
     */
    #rejectRelayed(hold, error, which) {
        const rejected = [];
        for (const [id, call] of this.#calls) {
            if (call.hold !== hold || call.kind !== "relayed")
                continue;
            if (call.unqueue() || which === "all")
                rejected.push(id);
        }
        const answer = wireError(error);
        for (const id of rejected)
            this.reply(id, { kind: "error", call: id, error: answer });
    }
    /**
     * Forgets a hold (released, refused or gone) and every call on it; local calls are aborted with `error` (its
     * object's end for a gone hold, `released` otherwise).
     */
    forget(hold, error) {
        if (this.#entries.get(hold.id) === hold)
            this.#entries.delete(hold.id);
        // Made by the first served call it aborts (most holds end with none): one reason for all of them, as before.
        let reason = error;
        let relayed;
        for (const [id, call] of this.#calls) {
            if (call.hold !== hold)
                continue;
            this.#calls.delete(id);
            if (call.kind === "served") {
                reason ??= stackless({ code: "released", message: `hold ${hold.id}: released` });
                call.abort.abort(reason);
            }
            else {
                relayed ??= [];
                relayed.push(call);
            }
        }
        // The forwarded ones end upstream with the hold (its `release`, sent before this, or the upstream's `gone`).
        if (relayed !== undefined)
            endAll(relayed);
        if (hold.kind === "served") {
            this.unbind(hold);
            this.#fenced.delete(hold);
        }
        this.#settle();
    }
    /**
     * A call ended with `reply` (a result or an error, its own or forwarded from upstream): its slot is free; nothing is
     * sent for one already gone. The state waiting for a slot goes first, past the window if it is full (decision "A
     * call's answer follows its state"): when the call settles at the consumer, every change this host committed before
     * answering is applied there.
     */
    reply(id, reply) {
        const call = this.#calls.get(id);
        if (call === undefined)
            return;
        this.#calls.delete(id);
        if (call.kind === "relayed")
            call.end(reply);
        // At most one extra message per answer, acknowledged before the call its answer frees a slot for (one direction keeps
        // its order): running calls and messages past the window stay within this side's N together.
        if (this.#waiting.size > 0)
            this.#sendWaiting(this.link.context);
        this.send(reply);
        this.#settle();
    }
    /**
     * Drops this side from its link once it holds nothing: no holds, no calls, no state and no event messages in flight.
     * Its origin's next hold makes a new one (origins are never reused), so a long-lived link keeps records only for live
     * work.
     */
    #settle() {
        if (this.#entries.size === 0 && this.#calls.size === 0 && this.#sent.length === 0 && this.#tickets.length === 0) {
            this.link.drop(this);
        }
    }
    /**
     * An event flush's entry for served hold `hold`'s event member `member` (an index into its binding's). While
     * this host's event window is full for this origin it is dropped as visited (counted), before anything is encoded:
     * nothing waits for a slow consumer, and no value is encoded only to be dropped (the window cannot change during a
     * flush: acks arrive in other turns, and this side sends one message per flush). Otherwise it is queued for this
     * flush's message of this origin, its value encoded once for every hold and link of the host (`part`).
     */
    queueEvent(hold, member, entry, flush) {
        const { metrics, eventWindow } = this.link.host;
        if (this.#eventsInFlight >= eventWindow) {
            metrics.counter("chord.events.dropped").add(1, { reason: "window" });
            return;
        }
        if (this.#events.length === 0)
            flush.sending(this);
        if (entry.part === undefined) {
            entry.part = this.link.part(jsonPart(entry.value), this.link.context);
            metrics.counter("chord.events.encodes").add(1);
        }
        this.#events = appended(this.#events, { hold, member, at: entry.at, value: entry.part });
    }
    /** The event flush visited every entry: this origin's admitted entries go as one `event` message, taking a slot. */
    sendEvents() {
        const events = this.#events;
        this.#events = NO_ITEMS;
        // The side closed during the flush.
        if (events.length === 0)
            return;
        this.#eventsInFlight++;
        this.#tickets.push(LOCAL);
        this.link.host.metrics.counter("chord.events.sent").add(events.length);
        // A list of its own (`Message` types it mutable): `appended` made it from the shared empty one, never written
        // again once handed off here.
        this.send({ kind: "event", events: events });
    }
    /** A hold's object is live: its `bound` goes now when a slot is free, else with the next free slot's bindings. */
    bind(hold, context) {
        if (this.#free) {
            this.#sendOwn({ kind: "bound", holds: [hold.boundEntry(context)] });
        }
        else {
            this.#binding.add(hold);
        }
    }
    /** A hold stopped waiting for a slot: it was forgotten. */
    unbind(hold) {
        this.#waiting.delete(hold);
        this.#binding.delete(hold);
        // Nothing waits any more: no wait to record.
        if (this.#waiting.size === 0)
            this.#waitingSince = undefined;
    }
    /**
     * A served hold left its object's binding with `error` (a failure, a removal or a version no longer bound; slice 7b
     * §6, model §5): as `unbind`, and its calls in flight rejected with `error` (each slot freed once). A hold unbinding
     * with `loading` keeps them (`unbind` alone).
     */
    unbound(hold, error) {
        this.unbind(hold);
        for (const [id, call] of this.#calls) {
            if (call.hold !== hold)
                continue;
            if (call.kind === "served")
                call.abort.abort(error);
            this.reply(id, { kind: "error", call: id, error: wireError(error) });
        }
    }
    /** A hold's members changed in the current batch; its flush sends or queues it. */
    touched(hold) {
        if (this.#touched.length === 0)
            this.link.host.batch.flushing(this.#flushBatch);
        this.#touched = appended(this.#touched, hold);
    }
    /**
     * `entries` whose holds this origin relayed over `from`, in one pass: the same array when all are, else a copy made
     * at the first one that is not.
     */
    #relayedOver(entries, from) {
        let kept;
        for (let i = 0; i < entries.length; i++) {
            const entry = entries[i];
            const relayed = this.#relayedHold(entry.hold, from) !== undefined;
            if (kept !== undefined) {
                if (relayed)
                    kept.push(entry);
            }
            else if (!relayed) {
                kept = entries.slice(0, i);
            }
        }
        return kept ?? entries;
    }
    /** The hold `id` of this origin when it is relayed over `from`. */
    #relayedHold(id, from) {
        const hold = this.#entries.get(id);
        return hold?.kind === "relayed" && hold.heldOn(from) ? hold : undefined;
    }
    /**
     * A hold message: a protocol error for a live id or compressed params (params are never compressed), otherwise
     * admitted (`Hold.start`, placed once the host published). Its activation chain is kept only from a trusted link (Q5); its
     * decoded limit is the link's, or the smaller one a parent stamped (Q2), and travels with it when it is relayed.
     */
    #hold(message) {
        if (this.#entries.has(message.hold))
            throw new Error(`hold ${message.hold}: the id is in use`);
        if (message.params instanceof DeflatedPart)
            throw new Error(`hold ${message.hold}: compressed params`);
        // Whom it acts for is decided here once (`#caller`), never passed on: a relay names it only on a route link.
        const { kind: _kind, origin: _origin, hold: id, principal: _principal, incarnation: _incarnation, chain, limit: stamped, ...fields } = message;
        const { link } = this;
        const limit = Math.min(link.limits.decoded, (link.role === "parent" ? stamped : undefined) ?? Infinity);
        const request = {
            ...fields,
            ...(chain !== undefined && link.trusted ? { chain } : {}),
            ...(limit === Infinity ? {} : { limit }),
        };
        const limits = limit === link.limits.decoded ? link.limits : { part: link.limits.part, decoded: limit };
        const hold = new Hold(id, this, this.#caller(message), limits, message.follows ?? NO_FOLLOW_SET);
        this.#entries.set(id, hold);
        hold.start(request);
    }
    /**
     * Whom a hold acts for: on a parent link the hold's own principal and incarnation when it names them, everywhere
     * else the link's principal and the peer's incarnation (a child cannot claim to be someone else).
     */
    #caller(message) {
        const { link } = this;
        // One for every hold of the side (the peer's `hello` came before any hold): callers are read, never compared.
        if (link.role !== "parent") {
            this.#linkCaller ??= { principal: link.principal, incarnation: link.peer };
            return this.#linkCaller;
        }
        // The message schema checked a principal's shape on an untrusted link; a trusted parent is believed.
        const principal = message.principal ?? link.principal;
        return { principal, incarnation: message.incarnation ?? link.peer };
    }
    /**
     * A `release`: the hold is forgotten and released. A relayed one is released upstream first: forgetting it frees its
     * forwarded calls' slots in the upstream window, and a call of another hold that takes one must reach the upstream
     * after this release, which ends the forwarded ones there (else the upstream counts one call too many).
     */
    #release(id) {
        const hold = this.#entries.get(id);
        if (hold === undefined)
            return;
        if (hold.kind === "relayed") {
            hold.release();
            this.forget(hold);
            return;
        }
        this.forget(hold);
        hold.release();
    }
    /**
     * A call: one on a hold this side does not know is ignored (Q1), more than this side's N at once and compressed
     * arguments from a child (clients never compress) are protocol errors. On a relayed hold it is forwarded, its
     * arguments checked against this link's part limit first (the bytes are here). On a served hold that is not callable
     * (not bound yet, nor rebinding by the names its consumer still has after a `loading`) it is
     * refused `not_ready`; its method is an index into the binding's methods (one outside them is a protocol error) and its
     * arguments are opened and parsed here within the hold's limits (past one the call fails `too_large/part`; a
     * malformed part is a protocol error), absent ones `null`. Arguments this host must inflate asynchronously are
     * inflated first, then the call is handled again.
     */
    #call(message) {
        if (this.#calls.has(message.call))
            throw new Error(`call ${message.call}: the id is in use`);
        const hold = this.#entries.get(message.hold);
        if (hold === undefined)
            return;
        // No window announced (a trusted link): no count closes the link (decision "Call windows only for untrusted links").
        if (this.#limit !== undefined && this.#calls.size >= this.#limit) {
            throw new Error(`call ${message.call}: more than ${this.#limit} calls`);
        }
        const { args: part, segments } = message;
        if (part instanceof DeflatedPart && this.link.role === "child") {
            throw new Error(`call ${message.call}: compressed arguments from a child`);
        }
        if (hold.kind === "relayed") {
            const error = part === undefined ? undefined : oversized(part, this.link.limits.part);
            if (error !== undefined) {
                this.#refuse(message.call, error);
                return;
            }
            const relayed = new RelayedCall(hold, message);
            this.#calls.set(message.call, relayed);
            // Registered first: a hold without an upstream link answers at once.
            hold.submit(relayed);
            return;
        }
        if (!hold.callable) {
            this.#refuse(message.call, hold.refusal);
            return;
        }
        const method = hold.method(message.method);
        if (this.link.inflates(part, hold.limits)) {
            return this.link.inflate([[part, hold.limits.decoded]], () => this.#call(message));
        }
        let json;
        try {
            json = part === undefined ? undefined : this.link.openPart(part, hold.limits, this.link.context);
        }
        catch (error) {
            if (!isChordError(error, "too_large"))
                throw error;
            this.#refuse(message.call, error);
            return;
        }
        const args = json === undefined ? null : parsePayload(json, segments);
        const call = { kind: "served", hold, bytes: method.resultBytes, abort: new AbortController() };
        this.#calls.set(message.call, call);
        // The caller's span over the link: its carrier with this host's adapter (absent or unknown: the adapter's root).
        const parent = parentOf(message.trace, this.link.host.telemetry);
        // Old work of another host's reload (`call.old`), honoured only from a trusted link (decision "Reload restarts
        // every affected object"): it runs on open old attempts here, and counts as this host's old work while it runs.
        if (message.old === true && this.link.trusted) {
            const { oldWork } = this.link.host;
            oldWork.open();
            const close = () => oldWork.close();
            this.#run(message.call, call, method.name, args, parent, asRemoteOldWork(this.link.context)).then(close, close);
            return;
        }
        this.#run(message.call, call, method.name, args, parent, this.link.context);
    }
    /**
     * Runs a call under `scope` (the link's context, marked when it is another host's old work) and sends its result
     * (absent when `null`) or error, unless it was aborted, released or gone meanwhile. A result that cannot be encoded
     * is sent as its error. Returns the handler's settling.
     */
    #run(id, call, method, args, parent, scope) {
        const context = withAbortSignal(call.abort.signal, scope);
        let running;
        try {
            running = call.hold.call(method, args, parent, context);
        }
        catch (error) {
            running = Promise.reject(error);
        }
        running.then((result) => {
            let reply;
            try {
                reply =
                    result === null || result === undefined
                        ? { kind: "result", call: id }
                        : this.#result(id, result, call.bytes, this.link.context);
            }
            catch (error) {
                reply = { kind: "error", call: id, error: wireError(error) };
            }
            this.reply(id, reply);
        }, (error) => this.reply(id, { kind: "error", call: id, error: wireError(error) }));
        return running;
    }
    /** Answers call `id` with `error` before it was admitted: it took no slot. */
    #refuse(id, error) {
        this.send({ kind: "error", call: id, error: wireError(error) });
    }
    #abort(id) {
        const call = this.#calls.get(id);
        if (call === undefined)
            return;
        this.#calls.delete(id);
        if (call.kind === "served") {
            call.abort.abort(new ChordError({ code: "aborted", message: `call ${id}: aborted by its caller` }));
            return;
        }
        // A call still waiting for its upstream window leaves it unsent; one forwarded is aborted upstream, then frees its
        // slot (the upstream counts it until the abort).
        if (call.unqueue())
            return;
        call.hold.abort(id);
        call.end();
    }
    /**
     * An `ack` answers the oldest message in flight: this host's own frees a slot, a relayed one is acknowledged to its
     * upstream link (closed meanwhile: nothing to do). An ack crossing nothing in flight is ignored. Before a relayed
     * `bound`'s ack goes upstream (the provider there stops decoding the old indexes then), the calls of the holds it
     * bound still waiting for the upstream window are rejected `unavailable`: they crossed the `loading` notice and carry
     * the old indexes; calls arriving after this ack were made with the new binding.
     */
    #ack() {
        const sender = this.#sent.shift();
        if (sender === undefined)
            return;
        switch (sender.kind) {
            case "local":
                this.#inFlight--;
                this.#ownAcked++;
                for (const hold of this.#fenced)
                    if (hold.acknowledged())
                        this.#fenced.delete(hold);
                this.#slotFreed();
                return;
            case "bound":
                for (const id of sender.holds) {
                    const hold = this.#relayedHold(id, sender.from);
                    if (hold === undefined)
                        continue;
                    const error = stackless({ code: "unavailable", message: `hold ${id}: rebound` });
                    this.#rejectRelayed(hold, error, "queued");
                }
                break;
            case "state":
                break;
        }
        // A relayed message implies the relay's number.
        sender.from.send({ kind: "ack", origin: this.#relay.origin });
    }
    /**
     * An event `ack`: its consumer consumed `count` more `event` messages of this origin, the first tickets: this host's
     * own free slots of its event window, a relayed one is returned to its upstream link (summed per link into one ack;
     * a link closed meanwhile takes nothing). Separate from the state window and its fence.
     */
    #eventAck(count) {
        let returned;
        for (let consumed = 0; consumed < count; consumed++) {
            const ticket = this.#tickets.shift();
            if (ticket === undefined)
                break;
            if (ticket.kind === "local") {
                this.#eventsInFlight--;
                continue;
            }
            returned ??= new Map();
            returned.set(ticket.from, (returned.get(ticket.from) ?? 0) + 1);
        }
        // A relayed ticket implies the relay's number.
        for (const [link, events] of returned ?? [])
            link.send({ kind: "ack", origin: this.#relay.origin, events });
    }
    /**
     * `hold` has a binding fence its consumer has not acknowledged (a rebinding's `bound` is about to go out): the
     * `ack`s of this host's own messages tell it until none is left.
     */
    fenced(hold) {
        this.#fenced.add(hold);
    }
    /** The number the next of this host's own `bound` and `state` messages gets (counted from 1). */
    get nextOwn() {
        return this.#ownSent + 1;
    }
    /**
     * Whether its consumer acknowledged this host's own message number `own`, so applied it: a call it sent after that
     * arrives after the `ack` (one direction keeps its order).
     */
    acknowledged(own) {
        return this.#ownAcked >= own;
    }
    /**
     * The end of a batch: while a slot is free and nothing waits, one `state` message with an entry per touched hold;
     * otherwise each touched hold's ops join its pending queues until a slot frees.
     */
    #flush(context) {
        const holds = this.#touched;
        // The side closed during the batch: nothing is sent.
        if (holds.length === 0)
            return;
        this.#touched = NO_ITEMS;
        // A hold touched in this batch may have left its binding since (a reload unbound it).
        if (this.#free) {
            let entries = NO_ITEMS;
            for (const hold of holds)
                if (hold.bound)
                    entries = appended(entries, hold.entry(context));
            if (entries.length > 0)
                this.#sendOwn({ kind: "state", holds: entries });
            return;
        }
        // A bound hold never waits for its binding.
        for (const hold of holds) {
            if (!hold.bound)
                continue;
            hold.queue();
            this.#waiting.add(hold);
            this.#waitingSince ??= performance.now();
        }
    }
    /** Whether this host's next message goes out now: a slot is free and nothing waits for one. */
    get #free() {
        return this.#binding.size === 0 && this.#waiting.size === 0 && this.#inFlight < WINDOW;
    }
    /**
     * A slot may be free: while there is room, the waiting state goes out as one message and the waiting bindings as
     * one `bound`, taking turns when both wait (state first), so neither a hold that keeps changing nor a stream of new
     * holds starves the other.
     */
    #slotFreed() {
        const context = this.link.context;
        while (this.#inFlight < WINDOW) {
            if (this.#binding.size > 0 && (this.#waiting.size === 0 || this.#bindingTurn)) {
                const holds = [...this.#binding];
                this.#binding.clear();
                this.#bindingTurn = false;
                // Every snapshot in one synchronous step: the binding shows all of them at one moment.
                this.#sendOwn({ kind: "bound", holds: holds.map((hold) => hold.boundEntry(context)) });
            }
            else if (this.#waiting.size > 0) {
                this.#sendWaiting(context);
            }
            else {
                return;
            }
        }
    }
    /**
     * The waiting state as one `state` message, taking a slot: a freed one, or one past the window before an answer;
     * none when nothing is left of it. Waiting bindings take the next slot.
     */
    #sendWaiting(context) {
        const holds = [...this.#waiting];
        this.#waiting.clear();
        this.#waited();
        this.#bindingTurn = this.#binding.size > 0;
        const entries = [];
        for (const hold of holds) {
            const entry = hold.pendingEntry(context);
            // Nothing left for it (ERNDL-1242: an unfollow dropped the only ops it waited with): no entry, no slot.
            if (entry.members.length > 0 || entry.failed.length > 0 || entry.retired.length > 0)
                entries.push(entry);
        }
        if (entries.length > 0)
            this.#sendOwn({ kind: "state", holds: entries });
    }
    /**
     * A call's result message, its part deflated above the threshold when this host compresses; with byte segments when
     * its method's result schema has a `bytes()` leaf.
     */
    #result(id, result, bytes, context) {
        const { json, segments } = payloadPart(result, bytes);
        const value = this.link.part(json, context);
        return { kind: "result", call: id, value, ...(segments === undefined ? {} : { segments }) };
    }
    /** The waiting state went out (or its holds left): how long it waited for its slot is recorded. */
    #waited() {
        if (this.#waitingSince === undefined)
            return;
        this.link.host.metrics.histogram("chord.backpressure.wait").record(performance.now() - this.#waitingSince);
        this.#waitingSince = undefined;
    }
    /** Sends one of this host's own `bound` or `state` messages, taking a slot. */
    #sendOwn(message) {
        this.#inFlight++;
        this.#ownSent++;
        this.#sent.push(LOCAL);
        if (message.kind === "state")
            this.link.host.metrics.counter("chord.link.state_messages").add(1);
        this.send(message);
    }
}
//# sourceMappingURL=provider.js.map