// A dense array becomes sparse under the operations that read it: freezing it, a hole, a named key,
// an element with attributes, or a RegExp's match array, which is sparse from the start. Each
// built-in still reads every element. Small records move between one inline pair, a layout and
// pairs again. Returns the number of the first check that fails, 0 when all pass.
function items(count) {
    const list = [];
    for (let i = 0; i < count; i++) list.push(i * 10);
    return list;
}

export function main() {
    // Freezing redefines each element, which makes the array sparse while it is walked.
    for (const count of [1, 2, 7, 8, 9, 33]) {
        const frozen = Object.freeze(items(count));
        if (!Object.isFrozen(frozen) || frozen.length !== count || frozen[count - 1] !== (count - 1) * 10) return 1;
        if (frozen.join() !== items(count).join() || Reflect.set(frozen, 0, 1)) return 2;
        const sealed = Object.seal(items(count));
        sealed[count - 1] = -1;
        if (!Object.isSealed(sealed) || sealed[count - 1] !== -1 || sealed.indexOf(-1) !== count - 1) return 3;
    }

    // Arrays made sparse each way, read by built-ins.
    const holed = items(5);
    holed[7] = 70;
    const named = items(5);
    named.label = 'orders';
    const shrunk = items(5);
    delete shrunk[1];
    const pinned = items(5);
    Object.defineProperty(pinned, 2, { value: 99, writable: false });
    if (holed.join() !== '0,10,20,30,40,,,70' || holed.length !== 8 || Object.keys(holed).length !== 6) return 4;
    if (named.slice(1, 3).join() !== '10,20' || named.label !== 'orders' || [...named].length !== 5) return 5;
    if (shrunk.join() !== '0,,20,30,40' || 1 in shrunk || shrunk.indexOf(20) !== 2) return 6;
    if (pinned[2] !== 99 || Reflect.set(pinned, 2, 1) || [...pinned].join() !== '0,10,99,30,40') return 7;
    if (JSON.stringify(Array.from(holed)) !== '[0,10,20,30,40,null,null,70]') return 8;
    if ([].concat(shrunk, pinned).length !== 10 || named.map(x => x + 1)[4] !== 41) return 9;
    if ([...holed].sort((a, b) => (b ?? -1) - (a ?? -1))[0] !== 70 || structuredClone(named).length !== 5) return 10;

    // A RegExp's match array is sparse from the start; built-ins read its elements by index.
    const match = /(?<item>[a-z]+)-(\d+)(x)?/d.exec('order sku-42');
    const [whole, item, quantity, extra] = match;
    if (whole !== 'sku-42' || item !== 'sku' || quantity !== '42' || extra !== undefined) return 11;
    if (match.join('|') !== 'sku-42|sku|42|' || match.index !== 6 || match.groups.item !== 'sku') return 12;
    if (match.indices[1].join() !== '6,9' || match.slice(1, 3).join() !== 'sku,42') return 13;
    if ('a1b22c'.split(/(\d+)/).join() !== 'a,1,b,22,c' || 'sku-1 sku-2'.match(/sku-\d/g).length !== 2) return 14;
    const found = 'order sku-42'.match(/([a-z]+)-(\d+)(x)?/);
    if (found.join('|') !== 'sku-42|sku|42|' || found[2] !== '42' || found.index !== 6) return 15;

    // One field stays inline; a second makes a layout; a delete goes back to pairs.
    const single = { total: 5 };
    single.currency = 'EUR';
    if (single.total !== 5 || single.currency !== 'EUR' || Object.keys(single).join() !== 'total,currency') return 16;
    delete single.total;
    single.status = 'paid';
    if (single.total !== undefined || Object.keys(single).join() !== 'currency,status') return 17;
    const keyed = { id: 1 };
    keyed[Symbol.iterator] = null;
    keyed.paid = true;
    if (keyed.id !== 1 || !keyed.paid || Object.keys(keyed).join() !== 'id,paid') return 18;
    const empty = {};
    empty.customer = 'ada';
    empty.customer = 'grace';
    if (empty.customer !== 'grace' || Object.keys(empty).length !== 1) return 19;
    return 0;
}
