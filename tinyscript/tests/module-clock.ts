const observed = Date.now();
let calls: number = 0;
const session = {charge: 6, started: observed};
export function read() {
    calls++;
    return session.started + session.charge + calls;
}
