// Relayed holds (§4, §22, R1; decision "Relay flow control per origin"): a hold that arrived on one link (downstream)
// and that this host neither serves nor parses, held again on its path's link (upstream) with the same id under its
// downstream origin's number there; messages are forwarded between the two with the origin rewritten and parts
// untouched. Forwarding a hold or a call is a `chord.relay` span under the arriving carrier, whose own carrier goes
// upstream (slice 9).
import { ChordError } from "../data/index.js";
import { revoked } from "../host/internal.js";
import { errorFromWire, wireError } from "../link/internal.js";
import { capped, carrierOf, ended, OpenSpan, parentOf, spanFailed, untraced } from "../telemetry.js";
import { actingFor } from "./hold.js";
const NEW = { kind: "new" };
const ENDED = { kind: "ended" };
/**
 * A downstream call on a relayed hold, as its downstream origin keeps it (decision "Call windows only for untrusted
 * links": a relay honours each upstream window): queued in its upstream link's window for the origin until a slot
 * forwards it (`send`), then in flight until its reply, its abort, its hold's end or the upstream's drop.
 */
export class RelayedCall {
    kind = "relayed";
    hold;
    message;
    #state = NEW;
    constructor(hold, message) {
        this.hold = hold;
        this.message = message;
    }
    /** Whether it was forwarded upstream and is not answered yet. */
    get forwarded() {
        return this.#state.kind === "forwarded";
    }
    /** Waits in `window` (its hold's upstream link's, for its origin), forwarded at once when a slot is free. */
    queue(window) {
        this.#state = { kind: "queued", window };
        window.submit(this);
    }
    /** Its window has a slot for it: forwarded upstream. */
    send() {
        // A window sends only the calls queued in it.
        const { window } = this.#state;
        this.#state = { kind: "forwarded", window, span: this.hold.call(this.message) };
    }
    /** Takes it out of its window when it still waits there (ended unsent); whether it did. */
    unqueue() {
        const state = this.#state;
        if (state.kind !== "queued")
            return false;
        this.#state = ENDED;
        state.window.remove(this);
        return true;
    }
    /**
     * Ends it: a waiting one leaves its window, a forwarded one frees its slot (which may forward the next waiting call)
     * and its span ends with `reply` (none: `aborted`).
     */
    end(reply) {
        const state = this.#state;
        this.#state = ENDED;
        if (state.kind === "queued")
            state.window.remove(this);
        if (state.kind !== "forwarded")
            return;
        if (state.span !== undefined)
            relayEnded(state.span, reply);
        state.window.freed();
    }
}
/**
 * Ends `calls` (of one hold or origin): the waiting ones leave their windows first, so a slot a forwarded one frees
 * never forwards one of them.
 */
export function endAll(calls) {
    for (const call of calls)
        call.unqueue();
    for (const call of calls)
        call.end();
}
/**
 * One relayed hold: `id` on its downstream origin, and the same id upstream on its path's current link (none while
 * the path has no link). It keeps its `hold` message to hold again on the next link. Calls, `abort`, `retry` and
 * `release` go upstream at once; what comes back is forwarded by its downstream origin (`ProviderSide.forward`). Two
 * downstream holds are two upstream holds, each with its own encoders (R1).
 */
export class RelayedHold {
    kind = "relayed";
    id;
    #downstream;
    /**
     * What the upstream hold asks for, with the chain and decoded limit this host honoured; its params owned, not a view
     * of the message they came in.
     */
    #request;
    /** Whom the hold acts for, sent on route links. */
    caller;
    #path;
    /** The upstream link while the path has one, and the downstream origin's number on it. */
    #upstream;
    /** Its `chord.relay` span until it is first held upstream (or dropped); none when this host records nothing. */
    #relaying;
    /**
     * The carrier of its first upstream hold: the relay span's, or the arriving one as it came when this host records
     * nothing; a re-hold's span links to it.
     */
    #trace;
    /** How many times it was held upstream. */
    #holds = 0;
    /** What its downstream was told holds it back (`withheld`), until it is told that it is admitted again. */
    #heldBack;
    /**
     * The follow set its downstream sent last (ERNDL-1242), as its latest `hold` or `follow` named it: a hold upstream
     * on a later link carries it, with its consumer's number.
     */
    #follows;
    constructor(id, downstream, request, caller, path) {
        this.id = id;
        this.#downstream = downstream;
        const { params, trace, ...fields } = request;
        // Params are never deflated: the provider side refused deflated ones.
        const owned = typeof params === "string" ? params : params.slice();
        this.#request = { ...fields, params: owned };
        this.#follows = fields.follows;
        this.#trace = trace;
        const adapter = downstream.link.host.telemetry;
        if (!untraced(adapter)) {
            this.#relaying = new OpenSpan(parentOf(trace, adapter), "chord.relay", this.#attributes("hold"));
            // Upstream the hold carries the relay's span (a relay that records nothing passes the carrier on as it came).
            this.#trace = carrierOf(this.#relaying.span) ?? trace;
        }
        this.caller = caller;
        this.#path = path;
    }
    /** Its `chord.relay` span until it is held upstream (a route's resolve links to it); none when not recorded. */
    get span() {
        return this.#relaying?.span;
    }
    /** Takes the pending hold's place downstream and holds upstream (now, or when the path has a link). */
    start() {
        this.#downstream.relayed(this);
        this.#path.attach(this);
    }
    /** Whether it is held on `link` now: only that link answers for it. */
    heldOn(link) {
        return this.#upstream?.link === link;
    }
    /** Holds on `link`, the path's link now: its kept `hold` message, with whom it acts for on a route link. */
    attach(link) {
        const origin = this.#downstream.relayTo(link);
        this.#upstream = { link, origin };
        const trace = this.#holdTrace(link);
        const follows = this.#follows;
        link.send({
            kind: "hold",
            origin,
            hold: this.id,
            ...this.#request,
            ...(follows === undefined ? {} : { follows }),
            ...(trace === undefined ? {} : { trace }),
            ...actingFor(link, this.caller),
        });
        this.#relayed("ok");
    }
    /**
     * The carrier of this upstream hold: the first one's; a re-hold after an upstream drop is a fresh `chord.relay` root
     * linked to the first (none when this host records nothing), never the first's again (review L1).
     */
    #holdTrace(link) {
        if (this.#holds++ === 0)
            return this.#trace;
        const adapter = link.host.telemetry;
        if (this.#trace === undefined || untraced(adapter))
            return undefined;
        const again = new OpenSpan(adapter, "chord.relay", this.#attributes("hold"));
        again.span.addLink({ context: parentOf(this.#trace, adapter) });
        const carrier = carrierOf(again.span);
        again.span.setAttributes({ outcome: "ok" });
        again.end();
        return carrier;
    }
    /**
     * A relay span's attributes: its host's `chord.host` (the downstream link's host), and names from the wire, bounded
     * by the message schema (untrusted links) and capped here.
     */
    #attributes(member) {
        const { type, address } = this.#request;
        return {
            "chord.host": this.#downstream.link.host.spanHost,
            type: capped(type),
            member,
            "upstream.kind": capped(address.kind),
        };
    }
    /** The upstream link dropped: downstream its calls fail and the hold goes loading until the path's next link. */
    dropped(error) {
        const upstream = this.#upstream;
        this.#upstream = undefined;
        if (upstream !== undefined)
            this.#downstream.upstreamDropped(this, error);
    }
    /** Its path's address cannot be reached for now: downstream it fails `waiting` with `error` until the next link. */
    unreachable(error) {
        this.#relayed("error", error);
        this.#downstream.send({ kind: "failed", hold: this.id, cause: { kind: "waiting", error: wireError(error) } });
    }
    /**
     * Its route's admission holds it back with `cause` (slice 14 §2.3): released upstream when it is held there (what
     * still arrives for it from that link is dropped: a link answers only for what is relayed over it); downstream its
     * calls, in flight and waiting, are rejected and it is told `failed` with the cause. It stays on its path: an allow
     * holds it again, under its id.
     */
    withheld(cause) {
        const upstream = this.#upstream;
        this.#upstream = undefined;
        upstream?.link.send({ kind: "release", origin: upstream.origin, hold: this.id });
        this.#relayed("error", cause.error);
        this.#heldBack = cause;
        this.#downstream.withheld(this, cause);
    }
    /**
     * Its route's admission allows it: a hold that was told what held it back is `loading` downstream from here on,
     * through the fence and its host's start, until its next `bound` (the caller has access again: it is not shown
     * "no access" meanwhile). A hold never told anything is loading already.
     */
    admitted() {
        if (this.#heldBack === undefined)
            return;
        this.#heldBack = undefined;
        this.#downstream.send({ kind: "loading", hold: this.id });
    }
    /**
     * Whether it waits for its path's link (a route still resolving, or a dropped link's next): a revocation ends it then,
     * since the link it is held on next gets no past `revoke` (§4).
     */
    get waiting() {
        return this.#upstream === undefined;
    }
    /** Revoked while it waited for its path's link: forgotten, and `gone` with `error` downstream. */
    revoked(error) {
        this.drop();
        this.#downstream.forget(this);
        this.#downstream.send({ kind: "gone", hold: this.id, error: wireError(error) });
    }
    /** `gone` from upstream: the hold is forgotten (the downstream origin forwards the message). */
    lost() {
        this.drop();
        this.#downstream.forget(this);
    }
    /**
     * A call from downstream (registered there under its id): it waits in its upstream link's window for this origin
     * and is forwarded (`call`) as a slot frees, at once when one is free and nothing waits (a trusted upstream announced
     * no window); its reply comes back by the origin. Without an upstream link it is answered at once: `unavailable`
     * (it crossed the `loading` notice), or, held back by its route's admission, what held it back (it crossed that
     * `failed`: `forbidden/revoked` for a denial, access withdrawn under a call already made).
     */
    submit(call) {
        const upstream = this.#upstream;
        if (upstream === undefined) {
            const error = this.#unreached();
            this.#downstream.reply(call.message.call, { kind: "error", call: call.message.call, error: wireError(error) });
            return;
        }
        call.queue(upstream.link.consumer.relayWindow(upstream.origin));
    }
    /** What a call that finds it on no upstream link is answered. */
    #unreached() {
        const cause = this.#heldBack;
        const label = `hold ${this.id}`;
        if (cause === undefined)
            return new ChordError({ code: "unavailable", message: `${label}: its upstream link is down` });
        return cause.kind === "denied" ? revoked(label, cause.error) : cause.error;
    }
    /**
     * Forwards a submitted call upstream, now that its window has a slot; returns its `chord.relay` span when this host
     * records.
     */
    call(message) {
        // A call waits only in its hold's current upstream window: the drop answers it first (`upstreamDropped`), a
        // release forgets it.
        const upstream = this.#upstream;
        // A downstream link that is not trusted (a page) cannot claim old work: its flag is dropped here.
        const forwarded = message.old === true && !this.#downstream.link.trusted ? unmarked(message) : message;
        const adapter = upstream.link.host.telemetry;
        if (untraced(adapter)) {
            upstream.link.send({ ...forwarded, origin: upstream.origin });
            return undefined;
        }
        const span = new OpenSpan(parentOf(message.trace, adapter), "chord.relay", this.#attributes(`#${message.method}`));
        const trace = carrierOf(span.span) ?? message.trace;
        upstream.link.send({ ...forwarded, origin: upstream.origin, ...(trace === undefined ? {} : { trace }) });
        return span;
    }
    /** A downstream `abort` of call `id`, forwarded. */
    abort(id) {
        const upstream = this.#upstream;
        upstream?.link.send({ kind: "abort", origin: upstream.origin, call: id });
    }
    /**
     * A downstream `follow` (its set numbered `n` by the consumer), kept for a later upstream hold, which carries the
     * consumer's own number, and forwarded as it is (a relay parses no part, and checks no index: the provider does).
     */
    follow(members, n) {
        // A message's lists are typed mutable; this one is never written.
        const follows = { members: members, n };
        this.#follows = follows;
        const upstream = this.#upstream;
        upstream?.link.send({ kind: "follow", origin: upstream.origin, hold: this.id, ...follows });
    }
    /** A downstream `retry`, forwarded with its hop budget as it is (a relay visits no object). */
    retry(message) {
        const upstream = this.#upstream;
        upstream?.link.send({ ...message, origin: upstream.origin });
    }
    /** Released downstream: released upstream (its calls with it) and no later link holds it. */
    release() {
        const upstream = this.#upstream;
        this.drop();
        upstream?.link.send({ kind: "release", origin: upstream.origin, hold: this.id });
    }
    /** No later link holds it (gone, or its downstream origin closed, which `closed` tells the upstream links). */
    drop() {
        this.#relayed("aborted");
        this.#upstream = undefined;
        this.#path.detach(this);
    }
    /** It was held upstream, failed or dropped first: its `chord.relay` span ends with `outcome`. */
    #relayed(outcome, error) {
        const relaying = this.#relaying;
        if (relaying === undefined)
            return;
        this.#relaying = undefined;
        if (error !== undefined)
            spanFailed(relaying.span, "relay_failed", error);
        relaying.span.setAttributes({ outcome });
        relaying.end();
    }
}
/**
 * A relayed call's `chord.relay` span ends with its `reply` forwarded downstream (`ok`, or the error's: `aborted` for
 * a cancel), or `aborted` without one (an abort, a release, a closed link).
 */
export function relayEnded(span, reply) {
    const outcome = reply === undefined
        ? "aborted"
        : reply.kind === "result"
            ? "ok"
            : ended(span.span, "relay_failed", errorFromWire(reply.error), undefined);
    span.span.setAttributes({ outcome });
    span.end();
}
/** `message` without its old-work flag (`call.old`), as a relay forwards it from a link that is not trusted. */
function unmarked(message) {
    const { old: _old, ...rest } = message;
    return rest;
}
//# sourceMappingURL=relay.js.map