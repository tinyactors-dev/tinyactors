/* Sessions inherit the service retry delay, unless they supply an override. */
export function main() {
    const defaults = Object.create(null);
    defaults.delay = 30;
    const healthy = Object.create(defaults);
    const congested = Object.create(defaults);
    congested.delay = 90;
    let due = 0;
    for (let tick = 0; tick < 10000; tick++) {
        const session = tick % 4 === 0 ? congested : healthy;
        due += tick + Number(session.delay);
    }
    return due;
}
