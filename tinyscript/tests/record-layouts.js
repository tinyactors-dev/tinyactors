export function sessions(count) {
    const rows = [];
    for (let i = 0; i < count; ++i) {
        rows.push({ id: i, attempt: 1, online: true, deadline: 30 });
    }
    return rows;
}

export function inspect(rows) {
    const left = rows[0], right = rows[1];
    if (JSON.stringify(left) !== '{"id":0,"attempt":1,"online":true,"deadline":30}') return 1;
    const defaults = { backoff: 7 };
    Object.setPrototypeOf(left, defaults);
    if (left.backoff !== 7 || right.backoff !== undefined) return 2;
    left.attempt = undefined;
    if (!Object.hasOwn(left, "attempt") || right.attempt !== 1) return 3;
    left.backoff = 9;
    if (left.backoff !== 9 || defaults.backoff !== 7 || Object.keys(left)[4] !== "backoff") return 4;
    const copy = { ...left };
    return copy.id === 0 && copy.attempt === undefined && copy.backoff === 9 ? 0 : 5;
}

export function main() { return inspect(sessions(128)); }

export function connections(count) {
    const rows = [];
    for (let id = 0; id < count; ++id) {
        rows.push({
            id, port: 443, online: true, retry: 0, timeout: 30, attempt: 1,
            protocol: 'wss', priority: 2, pending: 0, sent: 0, received: 0, version: 1,
            compressed: false, closed: false, closeCode: 0, heartbeat: 10, limit: 32,
            owner: {id}
        });
    }
    return rows;
}

export function inspectConnections(rows) {
    const first = rows[0], second = rows[1];
    if (first.owner.id !== 0 || second.owner.id !== 1 || first.protocol !== 'wss') return 1;
    first.owner = second.owner;
    const defaults = {region: 'west'};
    Object.setPrototypeOf(first, defaults);
    const copy = {...first};
    if (copy.owner !== second.owner || Object.keys(copy)[17] !== 'owner' || first.region !== 'west') return 2;
    const tag = Symbol('session');
    first[tag] = true;
    return first[tag] && first.heartbeat === 10 && first.owner === second.owner && !second[tag] ? 0 : 3;
}
