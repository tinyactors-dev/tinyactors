function record(events, label) { return events.push(label); }

export function main() {
    const events = [];
    if (record(events, "ready") !== 1 || events[0] !== "ready") return 1;
    const push = events.push;
    const pop = events["pop"];
    if (push !== Array.prototype.push || pop !== [].pop || push.name !== "push" ||
        push.length !== 1 || pop.name !== "pop" || pop.length !== 0) return 2;
    if (Object.getPrototypeOf(events) !== Array.prototype || events.__proto__ !== Array.prototype ||
        Object.getPrototypeOf(Array.prototype) !== Object.prototype ||
        Object.hasOwn(events, "push") || !("pop" in events) ||
        !Object.hasOwn(Array.prototype, "push") || Object.keys(Array.prototype).length !== 0) return 3;
    if (events["push"]() !== 1 || events.push(undefined, "a", "b", "c") !== 5 ||
        !Object.hasOwn(events, 1) || events[1] !== undefined || events[4] !== "c") return 4;
    if (Reflect.apply(push, events, [1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16]) !== 21 ||
        events[20] !== 16 || Reflect.apply(pop, events, [5]) !== 16) return 5;

    const replace = () => { events.push = () => 87; return "before override"; };
    if (events.push(replace()) !== 21 || events[20] !== "before override" || events.push() !== 87) return 6;
    Array.prototype.push = function (x) { return this.length + x; };
    if ([1].push(7) !== 8 || events.push() !== 87) return 7;
    Array.prototype.push = push;
    if ([].push("restored") !== 1 || Object.keys(Array.prototype).length !== 0) return 8;
    events.push = undefined;
    let effects = 0;
    const note = () => { effects = 1; };
    try { events.push(note()); return 9; }
    catch (e) { if (e.name !== "TypeError" || effects !== 1) return 10; }

    Array.prototype[8] = "inherited";
    const holes = Array(9);
    if (holes[8] !== "inherited" || !(8 in holes) || Object.hasOwn(holes, 8) ||
        holes.pop() !== "inherited" || holes.length !== 8 || holes.pop() !== undefined) return 11;
    const dense = Array(10);
    const sparseSet = new Set(dense);
    if (sparseSet.size !== 2 || !sparseSet.has(undefined) || !sparseSet.has("inherited")) return 26;
    dense[9] = "own";
    if ([].concat(dense)[8] !== "inherited" || new Set(dense).size !== 3 ||
        dense.map(x => x)[8] !== "inherited") return 27;
    Array.prototype.length = 0;

    const parent = {length:"2.8", 1:"parent"};
    const borrowed = Object.create(parent);
    if (Reflect.apply(pop, borrowed, []) !== "parent" || borrowed.length !== 1 || parent[1] !== "parent") return 12;
    if (Reflect.apply(push, borrowed, [6, 8, 11]) !== 4 || borrowed[1] !== 6 || borrowed[3] !== 11) return 13;
    if (Reflect.apply(pop, borrowed, []) !== 11 || 3 in borrowed || borrowed.length !== 3) return 14;
    const inline = {0:"last", length:1};
    if (Reflect.apply(pop, inline, []) !== "last" || 0 in inline || inline.length !== 0) return 15;
    const tooBig = {length:9007199254740991};
    try { Reflect.apply(push, tooBig, [3]); return 16; }
    catch(e) { if (e.name !== "TypeError" || Object.hasOwn(tooBig,9007199254740991)) return 17; }
    const sparse = Array(4294967294);
    try { sparse.push(1,2,3); return 18; }
    catch(e) {
        if (e.name !== "RangeError" || sparse.length !== 4294967295 ||
            sparse[4294967294] !== 1 || sparse[4294967295] !== 2 || sparse[4294967296] !== 3) return 19;
    }
    const bigLength = {length:1n};
    try { Reflect.apply(pop,bigLength,[]); return 20; }
    catch(e) { if (e.name !== "TypeError" || bigLength.length !== 1n) return 21; }
    try { pop(); return 22; } catch(e) { if (e.name !== "TypeError") return 23; }
    try { Reflect.apply(push, "", []); return 24; } catch(e) { if (e.name !== "TypeError") return 25; }
    return 0;
}
