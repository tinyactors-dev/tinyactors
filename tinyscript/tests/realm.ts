export function initialize() {
    const session = {attempts: 0, deadline: 0};
    session.self = session;
    return session;
}
export function disconnected(session: any, at: number) {
    session.attempts = session.attempts + 1;
    session.deadline = at + 30;
}
export function retry(session: any, at: number) {
    return session.self === session && session.attempts > 0 && at >= session.deadline;
}
export function monitor(session: any) {
    return () => session.attempts;
}
export function inspect(probe: any) {
    return probe();
}
export function subscribe() { return new Map([[1, 21]]); }
export function offset(table: Map<number, number>) { return table.get(1); }
export function clock() { return Date.now(); }
export function failWithRecord() { throw {attempts: 17}; }
export function attempts(session: any) { return session.attempts; }
export function failAfterClock(session: any) {
    try { throw session; }
    finally { session.observed = Date.now(); }
}
export function observed(session: any) { return session.observed; }
export function failWithType() { throw new TypeError("disconnected"); }
export function inspectError(e: any) {
    return Error.isError(e) && Object.getPrototypeOf(e) === TypeError.prototype &&
        e.toString() === "TypeError: disconnected";
}
let latest;
export function remember() { latest = {name: 'controller', values: [42]}; }
export function recall() { return latest === undefined ? -1 : Number(latest.values[0]); }
export function forget() { latest = undefined; }
