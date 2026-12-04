function Session() {}
export function main() {
    const initial = Session.prototype;
    const connection = Object.create(initial);
    const nested = Object.create(connection);
    if (!(nested instanceof Session) || ({} instanceof Session) || (2 instanceof Session)) return 1;
    Session.prototype = {};
    if (nested instanceof Session || !(Object.create(Session.prototype) instanceof Session)) return 2;
    Object.setPrototypeOf(connection, Session.prototype);
    if (!(nested instanceof Session)) return 3;
    if (!([] instanceof Array) || Array.prototype instanceof Array) return 4;
    const matcher = { allowed: 21, [Symbol.hasInstance](x) { return x === this.allowed ? "yes" : ""; } };
    if (!(21 instanceof matcher) || 22 instanceof matcher) return 5;
    matcher[Symbol.hasInstance] = null;
    try { 3 instanceof matcher; return 6; } catch (e) { if (e.name !== "TypeError") return 7; }
    matcher[Symbol.hasInstance] = 4;
    try { 3 instanceof matcher; return 8; } catch (e) { if (e.name !== "TypeError") return 9; }
    Session.prototype = 0;
    if (0 instanceof Session) return 10;
    try { connection instanceof Session; return 11; } catch (e) { if (e.name !== "TypeError") return 12; }
    try { 3 instanceof null; return 13; } catch (e) { if (e.name !== "TypeError") return 14; }
    return 0;
}
