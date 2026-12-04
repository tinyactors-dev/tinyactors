interface Leaf { code: number }
interface Base { kind: string; link?: Leaf }
interface Tagged extends Base { tag: string }
interface Timed extends Base { time: number }
interface Row extends Tagged, Timed { link: Leaf; score?: number }
type Stamp = Timed & { score?: number };
type Report = Row & Stamp & { count: number };
export function score(value: Report) { return value.score; }
export function increment<T extends Row & { count: number }>(value: T) { return value.count += 1; }
export function update(value: Tagged & Timed & { score?: number }, n: number) { return value.score = n; }
export function nested(value: { record: Base & Timed }) { return value.record.link.code; }
function capture(value: Row) { return () => value.time; }
function late(value: Later) { return value.label; }
interface Later extends Base { label: string }
type CycleA = CycleB & Base;
type CycleB = CycleA;
export function cycle(value: CycleA) { return value.tag; }
interface Refined extends Base { link: Leaf & { route: number } }
export function route(value: Refined) { return value.link.route; }

type View = Readonly<Partial<Row>>;
export function optional(value: View) { return value.score; }
export function channel(value: Required<Record<"kind" | "channel", string>> & Row) { return value.channel; }
function shadow<Readonly extends {x: number}>(v: Readonly) { return v.x; }

export function main() {
    const row = {kind: "open", link: {code: 2}, tag: "idle", time: 12, score: 11, count: 4};
    if (score(row) !== 11 || increment(row) !== 5 || update(row, 31) !== 31) return 1;
    if (score(row) !== 31 || nested({record: row}) !== 2 || capture(row)() !== 12) return 2;
    const reordered = {count: 40, score: 7, time: 8, tag: "closed", link: {code: 3}, kind: "done"};
    if (score(reordered) !== 7 || increment(reordered) !== 41 || nested({record: reordered}) !== 3) return 3;
    const inherited = Object.create({count: 2, time: 8, tag: "open", label: "late"});
    if (score(inherited) !== undefined || increment(inherited) !== 3 || capture(inherited)() !== 8) return 4;
    if (late(inherited) !== "late" || cycle(inherited) !== "open") return 5;
    let reads = 0, writes = 0;
    Object.defineProperty(inherited, "score", {get() { ++reads; return this.actual; }, set(n) { ++writes; this.actual = n; }});
    if (update(inherited, 7) !== 7 || score(inherited) !== 7 || reads !== 1 || writes !== 1) return 6;
    if (route({link: {route: 70}}) !== 70) return 7;
    if (optional(row) !== 31 || optional({kind:"new"}) !== undefined || optional(inherited) !== 7) return 8;
    if (channel({channel: "ws"}) !== "ws" || shadow({x: 4}) !== 4) return 9;
    Object.freeze(row);
    try { update(row, 3); return 10; } catch (e) { if (e.name !== "TypeError") return 11; }
    return 0;
}
