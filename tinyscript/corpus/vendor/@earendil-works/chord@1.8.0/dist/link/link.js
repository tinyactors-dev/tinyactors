// Links (§3): an ordered, bidirectional channel of messages between two hosts, and the in-memory pair.
/** Two ends of one link: what one sends, the other receives asynchronously (a microtask later), in order. */
export function memoryLinkPair() {
    const a = new MemoryLink();
    const b = new MemoryLink();
    a.peer = b;
    b.peer = a;
    return [a, b];
}
/**
 * What every link end shares: the one message listener (messages that arrived before it are queued for it), the one
 * close listener, and closing once. Subclasses move the bytes: `deliver` what arrived, `ended` when the transport
 * closed, and implement `send` and `close`.
 */
export class LinkEnd {
    #closed = false;
    #listener;
    /** Messages that arrived before the listener was set. */
    #queued = [];
    #closeListener;
    get closed() {
        return this.#closed;
    }
    onMessage(listener) {
        // A closed end delivers nothing: keeping the listener would keep its owner.
        if (this.#closed)
            return;
        this.#listener = listener;
        // A listener may close the link: what is still queued then is dropped.
        for (const message of this.#queued.splice(0)) {
            if (this.#closed)
                return;
            listener(message);
        }
    }
    onClose(listener) {
        if (this.#closed)
            listener();
        else
            this.#closeListener = listener;
    }
    /** A message arrived; dropped once closed. */
    deliver(message) {
        if (this.#closed)
            return;
        if (this.#listener === undefined)
            this.#queued.push(message);
        else
            this.#listener(message);
    }
    /** Closes this end (once): nothing is delivered any more, and nothing the listeners reach is kept. */
    ended() {
        if (this.#closed)
            return;
        this.#closed = true;
        const listener = this.#closeListener;
        this.#listener = undefined;
        this.#closeListener = undefined;
        this.#queued = [];
        listener?.();
    }
}
/**
 * One end of a memory link. Closing it closes this end at once and the peer a microtask later, as a transport would.
 * Portable: `queueMicrotask` only.
 */
class MemoryLink extends LinkEnd {
    peer;
    send(message) {
        if (this.closed)
            return;
        const peer = this.peer;
        queueMicrotask(() => peer.deliver(message));
    }
    close() {
        if (this.closed)
            return;
        const peer = this.peer;
        this.#end();
        queueMicrotask(() => peer.#end());
    }
    #end() {
        this.peer = undefined;
        this.ended();
    }
}
//# sourceMappingURL=link.js.map