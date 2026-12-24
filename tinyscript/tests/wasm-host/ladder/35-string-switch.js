// Large literal switches partition by UTF-16 length, but still test exact strings in source
// order. Unknown tagged discriminants must never run a conversion hook or read .length.
let reads = 0;
const events = [];

function classify(value) {
    switch ((reads++, value)) {
    case '': return 0;
    case 'id': return 1;
    case 'sku': return 2;
    case 'paid': return 3;
    case 'order': return 4;
    case 'refund': return 5;
    case 'invoice': return 6;
    case 'shipping': return 7;
    default: return -1;
    case 'cancelled': return 8;
    case 'authorized': return 9;
    case 'fulfilled': return 10;
    case 'charge': return 11;
    case 'é': return 12;
    case 'e\u0301': return 13;
    case '😀': return 14;
    case '\ud800': return 15;
    case '\udc00': return 16;
    case '\0': return 17;
    case 'a\0b': return 18;
    case '\u00e9': return 99; // The earlier spelling wins.
    case '\ud83d\ude00': return 99;
    case 'paid': return 99;
    }
}

function fallthrough(value) {
    let result = '';
    switch (value) {
    case 'paid': result += 'P';
    default: result += 'D';
    case 'id': result += 'I';
    case 'invoice': result += 'V'; break;
    case 'sku':
    case 'refund': result += 'R';
    case 'shipping': result += 'S'; break;
    case 'order': result += 'O';
    case 'cancelled': result += 'C';
    }
    return result;
}

function withoutDefault(value) {
    let result = 0;
    switch (value) {
    case 'paid': result = 1; break;
    case 'id': result = 2; break;
    case 'sku': result = 3; break;
    case 'refund': result = 4; break;
    case 'invoice': result = 5; break;
    case 'shipping': result = 6; break;
    case 'order': result = 7; break;
    case 'cancelled': result = 8; break;
    }
    return result;
}

function probe(key) {
    events.push(key);
    return key;
}

// One dynamic case excludes the whole switch from the literal fast path. Its side effects
// still occur before looking for matches after default, and never after an earlier match.
function dynamic(value) {
    switch (value) {
    case 'paid': return 1;
    case 'id': return 2;
    case probe('sku'): return 3;
    case 'refund': return 4;
    default: return -1;
    case 'invoice': return 5;
    case 'shipping': return 6;
    case 'order': return 7;
    case probe('cancelled'): return 8;
    case 'authorized': return 9;
    }
}

// Lengths 2, 4, 6, 8 leave holes in the table; a below-range length underflows its index.
function holes(value) {
    switch (value) {
    default: return -1;
    case 'id': return 1;
    case 'to': return 2;
    case 'paid': return 3;
    case 'item': return 4;
    case 'refund': return 5;
    case 'charge': return 6;
    case 'shipping': return 7;
    case 'checkout': return 8;
    }
}

// Neither a single bucket nor a very sparse length range should require a length table.
function sameLength(value) {
    switch (value) {
    case 'paid': return 1;
    case 'item': return 2;
    case 'cart': return 3;
    case 'ship': return 4;
    case 'bill': return 5;
    case 'cost': return 6;
    case 'sale': return 7;
    case 'hold': return 8;
    default: return -1;
    }
}

function sparse(value) {
    switch (value) {
    case 'id': return 1;
    case 'sku': return 2;
    case 'paid': return 3;
    case 'order': return 4;
    case 'refund': return 5;
    case 'invoice': return 6;
    case 'shipping': return 7;
    case 'a-very-long-order-status-that-must-not-create-a-large-table': return 8;
    default: return -1;
    }
}

// typeof is statically a string: this uses the same partition without a dynamic tag guard.
function typeName(value) {
    switch (typeof value) {
    case 'undefined': return 0;
    case 'object': return 1;
    case 'boolean': return 2;
    case 'number': return 3;
    case 'string': return 4;
    case 'function': return 5;
    case 'symbol': return 6;
    case 'bigint': return 7;
    default: return -1;
    }
}

function expect(actual, wanted) {
    if (actual !== wanted) throw new Error('switch result: ' + actual + ' instead of ' + wanted);
}

export function main() {
    const keys = ['', 'id', 'sku', 'paid', 'order', 'refund', 'invoice', 'shipping', 'cancelled',
        'authorized', 'fulfilled', 'charge', 'é', 'e\u0301', '😀', '\ud800', '\udc00', '\0', 'a\0b'];
    for (let index = 0; index < keys.length; index++) {
        expect(classify(keys[index]), index);
        // Equal runtime strings are not necessarily the literal's handle.
        expect(classify(('prefix' + keys[index]).slice(6)), index);
    }
    expect(reads, keys.length * 2);
    for (const value of ['unknown', 'ip', 'paie', 'fulfill', 'a\0c', '\ud801', '\ufffd',
        'long-status-outside-the-table', 0, 1, -0, NaN, Infinity, true, false, null, undefined,
        1n, Symbol('paid'), new String('paid'), [], function order() {},
        { get length() { throw new Error('length read'); },
            [Symbol.toPrimitive]() { throw new Error('coerced'); } },
        new Proxy({}, { get() { throw new Error('proxy read'); } })]) {
        const before = reads;
        expect(classify(value), -1);
        expect(reads, before + 1);
        expect(withoutDefault(value), 0);
    }
    expect(fallthrough('paid'), 'PDIV');
    expect(fallthrough('missing'), 'DIV');
    expect(fallthrough('id'), 'IV');
    expect(fallthrough('invoice'), 'V');
    expect(fallthrough('sku'), 'RS');
    expect(fallthrough('refund'), 'RS');
    expect(fallthrough('shipping'), 'S');
    expect(fallthrough('order'), 'OC');
    expect(fallthrough('cancelled'), 'C');
    expect(withoutDefault('cancelled'), 8);
    expect(dynamic('paid'), 1);
    expect(events.join(','), '');
    expect(dynamic('invoice'), 5);
    expect(events.join(','), 'sku');
    expect(dynamic('missing'), -1);
    expect(events.join(','), 'sku,sku,cancelled');
    expect(holes(''), -1);
    expect(holes('a'), -1);
    expect(holes('sku'), -1);
    expect(holes('order'), -1);
    expect(holes('id'), 1);
    expect(holes('checkout'), 8);
    expect(sameLength('hold'), 8);
    expect(sameLength('none'), -1);
    expect(sparse('shipping'), 7);
    expect(sparse('missing'), -1);
    const types = [undefined, null, true, 1, 'paid', function order() {}, Symbol('order'), 1n];
    for (let index = 0; index < types.length; index++) expect(typeName(types[index]), index);
    return 'string switches ok';
}
