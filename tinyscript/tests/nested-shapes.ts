interface Connection { host: string; port: number }
type Endpoint = {connection: Connection};
function port(endpoint: Endpoint) { return endpoint.connection.port; }
function replace(endpoint: {connection?: {host: string; port: number}}, n: number) {
    return endpoint.connection.port = n;
}

export function main() {
    const endpoint = {connection: {host: "old", port: 23}};
    if (port(endpoint) !== 23 || replace(endpoint, 42) !== 42) return 1;
    const reordered = {port: 80, host: "new"};
    const borrowed = Object.create({connection: reordered});
    if (port(borrowed) !== 80 || replace(borrowed, 443) !== 443 || reordered.port !== 443) return 2;
    const parent = {port: 22};
    const inherited = Object.create(parent);
    endpoint.connection = inherited;
    if (port(endpoint) !== 22 || replace(endpoint, 450) !== 450 || parent.port !== 22) return 3;
    endpoint.connection = null;
    try { port(endpoint); return 4; } catch (e) { if (e.name !== "TypeError") return 5; }
    let reads = 0, writes = 0;
    const values = {host: "shared", port: 23};
    Object.defineProperty(values, "port", {
        get: function() { ++reads; return this.actual; },
        set: function(n) { ++writes; this.actual = n; },
        configurable: true
    });
    const connection = Object.create(values);
    connection.actual = 7;
    Object.defineProperty(endpoint, "connection", {get: () => connection});
    if (port(endpoint) !== 7 || reads !== 1) return 6;
    if (replace(endpoint, 31) !== 31 || writes !== 1 || connection.actual !== 31) return 7;
    Object.freeze(values);
    if (!Object.isFrozen(values) || reads !== 1 || writes !== 1) return 8;
    if (replace(endpoint, 41) !== 41 || connection.actual !== 41 || writes !== 2) return 9;
    if (Object.getOwnPropertyDescriptor(values, "port").configurable) return 10;
    return 0;
}
