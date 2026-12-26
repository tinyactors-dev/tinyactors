type Alias = RuntimeSession;

export function port(session: Alias) { return session.port; }
function dynamicPort(session: {host: string; readonly port?: any}) { return session.port; }
function size(value: { readonly length: any }) { return value.length; }
export function typedSize(value: { readonly length: number }) { return value.length; }
function tag(value: { meta: { tag: string }, 'tag'?: string }) { return value.tag; }
function generic(value: RuntimeSession | null) { return value.port; }

export interface RuntimeSession {
    host: string;
    readonly port?: number;
}

export function main() {
    const open = {host: "localhost", port: 80};
    const reordered = {port: 443, host: "localhost"};
    if (port(open) !== 80 || port(reordered) !== 443) return 1;
    const inherited = {host: "localhost", stale: 999};
    if (port(inherited) !== undefined) return 2;
    Object.setPrototypeOf(inherited, {port: 81});
    if (port(inherited) !== 81) return 3;
    inherited.port = "copied";
    if (dynamicPort(inherited) !== "copied") return 4;
    if (size("abc") !== 3 || size([1, 2]) !== 2 || size(42) !== undefined) return 5;
    if (typedSize("abc") !== 3 || typedSize([1, 2]) !== 2) return 5;
    if (tag({meta: {tag: "nested"}, tag: "outer"}) !== "outer") return 6;
    if (generic(reordered) !== 443) return 7;
    const reader = (s: RuntimeSession) => s.port;
    if (reader(reordered) !== 443) return 8;
    const shadow = (s: RuntimeSession) => { { let s = {port: 0}; if (s.port !== 0) return 0; } return s.port; };
    if (shadow(reordered) !== 443) return 9;
    return 0;
}
