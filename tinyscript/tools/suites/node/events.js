// node:events for the suites harness: EventEmitter and once(), pure, without the host.

export class EventEmitter {
    constructor() {
        this._events = new Map();
        this._maxListeners = 10;
    }

    _list(name) {
        if (this._events === undefined) this._events = new Map();
        let list = this._events.get(name);
        if (list === undefined) { list = []; this._events.set(name, list); }
        return list;
    }

    on(name, listener) {
        this.emit("newListener", name, listener);
        this._list(name).push({listener, once: false});
        return this;
    }

    addListener(name, listener) {
        return this.on(name, listener);
    }

    prependListener(name, listener) {
        this._list(name).unshift({listener, once: false});
        return this;
    }

    once(name, listener) {
        this._list(name).push({listener, once: true});
        return this;
    }

    prependOnceListener(name, listener) {
        this._list(name).unshift({listener, once: true});
        return this;
    }

    off(name, listener) {
        const list = this._list(name);
        for (let index = list.length - 1; index >= 0; index--) {
            if (list[index].listener === listener) { list.splice(index, 1); break; }
        }
        return this;
    }

    removeListener(name, listener) {
        return this.off(name, listener);
    }

    removeAllListeners(name) {
        if (name === undefined) this._events = new Map();
        else if (this._events !== undefined) this._events.delete(name);
        return this;
    }

    emit(name, ...args) {
        const list = this._events === undefined ? undefined : this._events.get(name);
        if (list === undefined || list.length === 0) {
            if (name === "error") throw args[0] instanceof Error ? args[0] : new Error(`Unhandled error. (${args[0]})`);
            return false;
        }
        for (const entry of list.slice()) {
            if (entry.once) this.off(name, entry.listener);
            entry.listener.apply(this, args);
        }
        return true;
    }

    listenerCount(name) {
        const list = this._events === undefined ? undefined : this._events.get(name);
        return list === undefined ? 0 : list.length;
    }

    listeners(name) {
        const list = this._events === undefined ? undefined : this._events.get(name);
        return list === undefined ? [] : list.map((entry) => entry.listener);
    }

    rawListeners(name) {
        return this.listeners(name);
    }

    eventNames() {
        const names = [];
        if (this._events !== undefined) for (const [name, list] of this._events) if (list.length > 0) names.push(name);
        return names;
    }

    setMaxListeners(count) {
        this._maxListeners = count;
        return this;
    }

    getMaxListeners() {
        return this._maxListeners;
    }
}

// The arguments of the emitter's next `name` event; an "error" event first rejects.
export function once(emitter, name) {
    return new Promise((resolve, reject) => {
        const onError = (error) => { emitter.off(name, onEvent); reject(error); };
        const onEvent = (...args) => { if (name !== "error") emitter.off("error", onError); resolve(args); };
        emitter.once(name, onEvent);
        if (name !== "error") emitter.once("error", onError);
    });
}

EventEmitter.EventEmitter = EventEmitter;
EventEmitter.once = once;
EventEmitter.defaultMaxListeners = 10;
export const defaultMaxListeners = 10;
export default EventEmitter;
