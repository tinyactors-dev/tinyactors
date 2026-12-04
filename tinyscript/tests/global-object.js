function publish(value) {
    globalThis.pending = value;
    return "later";
}

export function main() {
    const realm = globalThis;
    if (realm.globalThis !== realm) return 1;
    if (typeof queue !== "undefined" || queueExists(realm)) return 2;
    realm.queue = undefined;
    if (queue !== undefined || !queueExists(realm)) return 3;
    queue = {items: [1, 2]};
    if (queue !== realm.queue || typeof (queue) !== "object") return 4;
    try { pending = publish(queue); return 5; }
    catch (e) { if (e.name !== "ReferenceError" || pending !== queue) return 6; }
    if (!Object.hasOwn(realm, "undefined") || realm.Infinity !== Infinity || !Number.isNaN(realm.NaN)) return 7;
    const inherited = Object.create(realm);
    try { inherited.Infinity = 0; return 8; }
    catch (e) { if (!Error.isError(e) || e.name !== "TypeError" || inherited.Infinity !== Infinity) return 9; }
    try { NaN = 3; return 10; }
    catch (e) { if (e.name !== "TypeError" || !Number.isNaN(NaN)) return 11; }
    globalThis = "temporary";
    if (globalThis !== "temporary" || typeof globalThis !== "string" || pending !== realm.queue) return 12;
    globalThis = realm;
    return 0;
}

function queueExists(realm) { return Object.hasOwn(realm, "queue"); }

export function publishedSize() {
    return typeof queue === "undefined" ? 0 : Number(queue.items.length);
}

export function channelName() { return "channel"; }
export function reservedName() { return "Infinity"; }
export function channelValue() { return {generation: 2}; }
export function inspectChannel() {
    try { Object.create(globalThis).channel = 3; return 0; }
    catch (e) { if (e.name !== "TypeError") return 0; }
    try { channel = "changed"; return 0; }
    catch (e) { if (e.name !== "TypeError" || Object.keys(globalThis).length !== 0) return 0; }
    return Number(channel.generation);
}
