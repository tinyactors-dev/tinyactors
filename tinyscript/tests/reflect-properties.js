export function main() {
    const symbol = Symbol("field");
    const parent = {[symbol]: 15, tag: 4};
    const item = Object.create(parent);
    item.own = undefined;
    const get = Reflect.get, has = Reflect.has, ownKeys = Reflect.ownKeys;
    const getParent = Reflect.getPrototypeOf, setParent = Reflect.setPrototypeOf;
    if (get(item, symbol) !== 15 || get(item, "tag", null) !== 4 || !has(item, "own") || has(item, "missing")) return 1;
    const keys = ownKeys(item);
    if (keys.length !== 1 || keys[0] !== "own" || ownKeys(parent)[1] !== symbol) return 2;
    const substitute = Object.create(null);
    if (get(item, "__proto__", substitute) !== null || get(item, "__proto__") !== parent) return 3;
    if (getParent(item) !== parent || !setParent(item, substitute) || getParent(item) !== substitute) return 4;
    if (has(item, symbol) || setParent(substitute, item) || getParent(substitute) !== null) return 5;
    if (setParent(Object.prototype, item) || !setParent(Object.prototype, null)) return 6;
    const list = [5, 6];
    if (!has(list, "length") || !has(list, 0) || get(list, 1) !== 6) return 7;
    if (getParent(list) !== Array.prototype || !setParent(list, parent) || get(list, symbol) !== 15) return 8;
    const a = new Map(), b = new Map();
    a.set(1,2);
    if (get(a, "size") !== 1 || get(a, "size", b) !== 0) return 9;
    try { get(a, "size", []); return 10; } catch (e) { if (e.name !== "TypeError") return 11; }
    try { get({}, "__proto__", null); return 12; } catch (e) { if (e.name !== "TypeError") return 13; }
    try { has("hello", "length"); return 14; } catch (e) { if (e.name !== "TypeError") return 15; }
    try { get(2, "toString"); return 16; } catch (e) { if (e.name !== "TypeError") return 17; }
    try { setParent(1, {}); return 18; } catch (e) { if (e.name !== "TypeError") return 19; }
    try { setParent({}, 2); return 20; } catch (e) { if (e.name !== "TypeError") return 21; }
    try { getParent(2); return 22; } catch (e) { if (e.name !== "TypeError") return 23; }
    if (get.name !== "get" || get.length !== 2 || ownKeys.name !== "ownKeys" || getParent.length !== 1) return 24;
    try { ownKeys(1); return 25; } catch (e) { if (e.name !== "TypeError") return 26; }
    try { Reflect.ownKeys("x"); return 27; } catch (e) { if (e.name !== "TypeError") return 28; }
    // A key object's toString runs as ToPropertyKey; its throw is the call's.
    const skuKey = { toString() { return "sku"; } };
    if (Reflect.get({ sku: 4 }, skuKey) !== 4) return 29;
    try { Reflect.get({}, { toString() { throw new RangeError("no key"); } }); return 30; } catch (e) { if (e.name !== "RangeError") return 31; }
    // Reflect.apply and apply take a list that is no array: its length getter, once, then its elements.
    const reads = [];
    const lines = (...items) => items.join();
    const invoice = { get length() { reads.push("length"); return 2; }, 0: "tea", 1: "milk" };
    const fees = new Number(0);
    Object.defineProperty(fees, "length", { get() { reads.push("fees"); return 1; } });
    if (Reflect.apply(lines, null, invoice) !== "tea,milk" || lines.apply(null, fees) !== "" || reads.join() !== "length,fees") return 32;
    try { Reflect.apply(lines, null, { get length() { throw new RangeError("no lines"); } }); return 33; } catch (e) { if (e.name !== "RangeError") return 34; }
    // An array's new length converts twice, ToUint32 then ToNumber; the second may lock the length,
    // which the definition then meets; two answers that differ are a RangeError.
    let basket = ["b1", "b2"], conversions = 0;
    const shrinking = { valueOf() { if (++conversions === 2) Object.defineProperty(basket, "length", { writable: false }); return 1; } };
    try { Object.defineProperty(basket, "length", { value: shrinking, writable: true }); return 35; } catch (e) { if (e.name !== "TypeError" || conversions !== 2 || basket.length !== 2) return 36; }
    basket = ["b1", "b2"]; conversions = 0;
    if (Reflect.defineProperty(basket, "length", { value: shrinking }) !== false || conversions !== 2) return 37;
    let drifts = 0;
    const drifting = { valueOf() { return ++drifts; } };
    try { Reflect.defineProperty([], "length", { value: drifting }); return 38; } catch (e) { if (e.name !== "RangeError" || drifts !== 2) return 39; }
    // An assignment and Reflect.set convert it the same way, on guest frames; a length the first
    // conversion locks fails the set, a TypeError for the assignment.
    basket = ["b1", "b2", "b3"]; conversions = 0;
    try { basket.length = shrinking; return 40; } catch (e) { if (e.name !== "TypeError" || conversions !== 2 || basket.length !== 3) return 41; }
    basket = ["b1", "b2", "b3"]; conversions = 0;
    if (Reflect.set(basket, "length", shrinking) !== false || conversions !== 2 || basket.length !== 3) return 42;
    const cartLines = ["tea", "milk", "bread"];
    if ((cartLines.length = { valueOf() { return 1; } }).valueOf() !== 1 || cartLines.length !== 1) return 43;
    // An array iterator over a list whose length is a getter reads its index first (a next() the
    // getter calls sees it unchanged) and sets the next before the element.
    let order, nesting = false, nested;
    const items = { get length() { if (!nesting) { nesting = true; nested = order.next().value; } return 2; } };
    order = Array.prototype.keys.call(items);
    if (order.next().value !== 0 || nested !== 0 || order.next().value !== 1 || !order.next().done) return 44;
    let seen = "";
    for (const line of Array.prototype.values.call({ get length() { return 2; }, 0: "tea", 1: "milk" })) seen += line;
    if (seen !== "teamilk") return 45;
    // Array.prototype.fill on a typed array converts an object value at each Set, on guest frames.
    let rounds = 0;
    const prices = new Float64Array(4);
    Array.prototype.fill.call(prices, { valueOf() { return ++rounds * 1.5; } }, 1);
    if (rounds !== 3 || prices.join() !== "0,1.5,3,4.5") return 46;
    return 0;
}
