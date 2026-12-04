type T = {late: number, x: number};
interface Point { x: number; y: number }
type Fixed = Record<"y" | "x", number>;
type Box<T> = { inner: T, publicValue: number };
interface Pair<T> { data: T; code: number }
function finite<T extends Fixed>(point: T) { return point.x; }
function finiteLocal(value: Record<'y' | 'x', number>) { return value.x; }
function pair<U>(value: Pair<U>) { return value.code; }
function box<T>(value: Box<T>) { return value.publicValue; }

function increment<T extends Point>(p: T) { return p.x += 1; }
function second<const T extends {y: any, x: any}>(p: T) { return p.x; }
function readDefault<T extends Point = Point>(p: T) { return p.y; }
function fallback<T extends Record<string, number>>(p: T) { return p.x; }
function unknown<T = Point>(p: T) { return p.x; }
function sourceAlias(p: T) { return p.x; }
function cascade<T extends Point, U extends T>(p: U) { return p.x; }
function nested<T extends Point>(p: T) {
    const inner = <T extends {later?: any, x: number}>(q: T) => q.x;
    return inner(p) + p.x;
}
function shadowsBuiltin<Array extends Point>(p: Array) { return p.x; }
function direct(p: Record<string, number>) { return p.x; }
export function main() {
    const p = {y: 3, x: 7};
    if (increment<Point>(p) !== 8 || second(p) !== 8 || readDefault(p) !== 3) return 1;
    if (fallback(p) !== 8 || unknown(p) !== 8 || sourceAlias(p) !== 8) return 2;
    if (cascade(p) !== 8 || nested(p) !== 16 || direct(p) !== 8) return 3;
    const anon = function <V extends Point>(arg: V) { return arg.y; };
    const methods = { value<K extends { x: any }>(arg: K) { return arg.x; } };
    if (anon(p) !== 3 || methods.value(p) !== 8) return 4;
    Object.setPrototypeOf(p, {z: 5});
    if (fallback({__proto__: p}) !== 8 || second({}) !== undefined) return 5;
    if (finite(p) !== 8 || finiteLocal(p) !== 8 || pair({code: 2, data: p}) !== 2 || box({publicValue: 9}) !== 9) return 6;
    if (shadowsBuiltin(p) !== 8) return 7;
    return 0;
}
