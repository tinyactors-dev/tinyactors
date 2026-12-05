// One link of a host (§3, §22): its channel, its role, the peer's principal, its limits per part, and both sides: a
// provider side per origin (holds and calls the peer sent, its own or a relay's for one of its downstream links) and
// the consumer side (holds and calls this host sent). Message kinds are directional, so each goes to its side; a
// revocation is honoured from the parent only. Parts are made and opened here, with the host's compressor, or inflated
// asynchronously for their owner when the host has none.
import { Channel, DeflatedPart, inflateAsync, openPart, originOf, originPart, } from "../link/internal.js";
import { ConsumerSide } from "./consumer.js";
import { ProviderSide } from "./provider.js";
/**
 * A link of a host, both directions over one channel. Closing it, from either end, ends both sides: the provider sides
 * release the peer's holds, the consumer side's holds go loading until their path's next link.
 */
export class HostLink {
    host;
    role;
    principal;
    /** Whether the link is trusted: activation chains on holds arriving on it are honoured (Q5). */
    trusted;
    /** The limits per part of what arrives on this link (Q2). */
    limits;
    /** The parent of the work arriving on this link. */
    context;
    consumer;
    /**
     * The provider side of each origin the peer sent holds for, made by its first and dropped once it holds nothing;
     * `origin` is honoured only on parent and route links, where a relay's messages arrive (decision "Origins only from
     * relays").
     */
    #providers = new Map();
    #channel;
    #opened;
    /** Aborted when the link closes: stops its asynchronous inflates at once. */
    #closing = new AbortController();
    /**
     * How many concurrent calls of one origin this side accepts, announced in `hello`: none on a link it was given as
     * trusted, else the host's `callWindow` (decision "Call windows only for untrusted links").
     */
    #calls;
    constructor(host, link, options, context) {
        this.host = host;
        this.role = options.role;
        this.principal = options.principal;
        this.trusted = options.trusted;
        this.limits = options.limits;
        this.#opened = options.opened;
        this.context = context;
        this.consumer = new ConsumerSide(this);
        const { codec, trusted } = options;
        const calls = trusted ? undefined : host.callWindow;
        this.#calls = calls;
        const report = (error) => host.report({ kind: "protocol_error", error });
        const channel = { codec, incarnation: host.incarnation, calls, trusted, report, metrics: host.metrics };
        this.#channel = new Channel(link, this, channel, context);
        host.metrics.upDownCounter("chord.links.open").add(1);
        // Last: a link closed already calls `closed` at once.
        this.#channel.start();
    }
    /** The peer's incarnation, from its `hello`. */
    get peer() {
        return this.#channel.peer;
    }
    /** Whether the peer's `hello` arrived (it may have arrived while the link was made). */
    get greeted() {
        return this.#channel.opened;
    }
    /** Whether the link is open; one closed already when made is not kept. */
    get open() {
        return !this.#channel.closed;
    }
    send(message) {
        this.#channel.send(message);
    }
    close() {
        this.#channel.close();
    }
    /** Runs `then` once everything the peer sent before it saw a `ping` sent now has arrived (see `Channel.fence`). */
    fence(then) {
        return this.#channel.fence(then);
    }
    /** The heartbeat (see `Channel.tick`). */
    tick(now, paused, ping, close) {
        this.#channel.tick(now, paused, ping, close);
    }
    opened() {
        // First: whoever asked knows the peer before anything else it sent is handled, and before this host sends.
        this.#opened?.(this.#channel.peer);
        this.consumer.opened(this.#channel.peerCalls);
        this.host.linkOpened(this);
    }
    /** A JSON part this host originates on this link: deflated above the threshold when the host compresses. */
    part(json, context) {
        return originPart(json, this.host.compression, context);
    }
    /** The JSON of a part arriving on this link, where it is owned, within `limits`. Throws as `openPart` does. */
    openPart(part, limits, context) {
        return openPart(part, limits, this.host.compression, context);
    }
    /**
     * Whether `part` waits for an asynchronous inflate before its owner can open it: deflated, not inflated yet, on a
     * host without a synchronous compressor, and within the wire limit (past it, opening refuses it uninflated).
     */
    inflates(part, limits) {
        return (part instanceof DeflatedPart &&
            part.inflated === undefined &&
            this.host.compression === undefined &&
            part.bytes.byteLength <= limits.part);
    }
    /**
     * Inflates `parts` (deflated parts an owner admitted, each with its decoded limit) one after another with the web
     * `DecompressionStream`, then lets the owner handle its message again (`handle`); the channel holds the link's later
     * messages until then. A link closed meanwhile stops the inflate at once and drops the message (race 13).
     */
    async inflate(parts, handle) {
        const { signal } = this.#closing;
        for (const [part, limit] of parts) {
            await inflateAsync(part, limit, signal, this.context);
            if (signal.aborted)
                return;
        }
        handle();
    }
    /**
     * A message from the peer, to its side. One whose owner first waits for an asynchronous inflate returns its promise:
     * the channel holds later messages until it settled.
     */
    message(message) {
        // A child (a tab, a TUI) relays nothing: its origins would each get their own call window and record.
        if (this.role === "child" && originOf(message) !== undefined) {
            throw new Error(`${message.kind}: an origin on a child link`);
        }
        switch (message.kind) {
            case "hold":
                this.#hold(message);
                break;
            case "release":
            case "follow":
            case "call":
            case "abort":
            case "retry":
            case "ack":
                // An origin this link has no holds for: its ids are unknown (Q1).
                return this.#providers.get(message.origin ?? 0)?.message(message);
            case "closed":
                this.#providers.get(message.origin)?.closed();
                this.#providers.delete(message.origin);
                break;
            case "bound":
            case "state":
            case "failed":
            case "loading":
            case "result":
            case "error":
            case "gone":
            case "event":
                return this.consumer.message(message);
            case "revoke":
                // Only the parent revokes; a child or a route cannot (race 6).
                // JSON from the parent, the app's revocation type there as here (the same app code).
                if (this.role === "parent")
                    this.host.revoke(message.revocation, this.context);
                break;
            default:
                // `hello`, `ping` and `pong` are the channel's.
                break;
        }
    }
    /** `provider` holds nothing any more: it goes (its relay's upstream links are told `closed`). */
    drop(provider) {
        if (this.#providers.get(provider.origin) !== provider)
            return;
        this.#providers.delete(provider.origin);
        provider.closed();
    }
    /** Ends the holds on this link that hold nothing and act for a principal `revoked` names (§4). */
    revokeUnbound(revoked, error) {
        for (const provider of this.#providers.values())
            provider.revokeUnbound(revoked, error);
    }
    closed(reason) {
        const { metrics } = this.host;
        metrics.upDownCounter("chord.links.open").add(-1);
        metrics.counter("chord.links.closed").add(1, { reason });
        this.#closing.abort();
        for (const provider of this.#providers.values())
            provider.closed();
        this.#providers.clear();
        this.consumer.closed();
        this.host.unlink(this);
        // Often a stalled peer: holders here wait for another link, which nothing else would tell (slice 15 §4).
        if (reason === "heartbeat")
            this.host.report({ kind: "link_closed", reason, role: this.role });
    }
    /** A `hold` goes to its origin's provider side, made for the origin's first. */
    #hold(message) {
        const origin = message.origin ?? 0;
        let provider = this.#providers.get(origin);
        if (provider === undefined) {
            provider = new ProviderSide(this, origin, this.#calls);
            this.#providers.set(origin, provider);
        }
        provider.message(message);
    }
}
//# sourceMappingURL=host-link.js.map