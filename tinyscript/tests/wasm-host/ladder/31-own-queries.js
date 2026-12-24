// for-in's own queries stay on the engine for records and string keys, even
// when indexed/boxed storage needs the runtime's general implementation.
function names(order) {
    const result = [];
    for (const key in order) result.push(key);
    return result;
}

function checked(actual, expected) {
    if (JSON.stringify(actual) !== JSON.stringify(expected)) throw new Error('own query result');
    return actual;
}

function* invoices(order) {
    for (const key in order) yield key;
}

export async function main() {
    const answers = [];
    const receipt = { id: 'invoice' };
    const parent = { inherited: receipt, blocked: 1 };
    const order = Object.create(parent);
    order.total = 17;
    order['10'] = 10;
    order['2'] = 2;
    Object.defineProperty(order, 'blocked', { value: 2 });
    Object.defineProperty(order, 'tax', { enumerable: true, get() { throw receipt; } });
    order[Symbol('private invoice')] = receipt;
    answers.push(checked(names(order), ['2', '10', 'total', 'tax', 'inherited']));
    const changed = { first: 1, cancelled: 2 };
    const visited = [];
    for (const key in changed) {
        visited.push(key);
        if (key === 'first') {
            delete changed.cancelled;
        }
    }
    answers.push(checked(visited, ['first']));

    // Numeric keys force the listing slow path; virtual indices force the own
    // descriptor slow path. None may call a getter or convert an object key.
    answers.push(checked(names(new String('ok')), ['0', '1']));
    answers.push(checked(names(new Uint8Array([7, 9])), ['0', '1']));
    answers.push(checked(names(new BigInt64Array([7n, 9n])), ['0', '1']));
    answers.push(checked(names(['paid', 'sent']), ['0', '1']));
    answers.push(checked(names('ok'), ['0', '1']));
    answers.push(checked(names(17), []), checked(names(null), []), checked(names(undefined), []));

    // Every proxy trap reenters a saved guest activation which itself performs
    // record own queries. A record with a proxy prototype must only fall back
    // when traversal reaches that proxy, not while testing the record's owns.
    const events = [];
    const target = { inherited: receipt, blocked: 1 };
    const proxy = new Proxy(target, {
        ownKeys(value) {
            events.push(['keys', names(value)]);
            return Reflect.ownKeys(value);
        },
        getOwnPropertyDescriptor(value, key) {
            events.push(['own', key, names({ receipt })]);
            return Object.getOwnPropertyDescriptor(value, key);
        },
        getPrototypeOf(value) {
            events.push(['parent', names({ receipt })]);
            return Object.getPrototypeOf(value);
        }
    });
    answers.push(checked(names(proxy), ['inherited', 'blocked']));
    const child = Object.create(proxy);
    child.total = 23;
    Object.defineProperty(child, 'blocked', { value: 3 });
    answers.push(checked(names(child), ['total', 'inherited']));
    answers.push(events);
    const callable = new Proxy(function invoice() {}, {
        ownKeys(value) { names({ receipt }); return Reflect.ownKeys(value); },
        getOwnPropertyDescriptor(value, key) {
            names({ receipt });
            return Object.getOwnPropertyDescriptor(value, key);
        }
    });
    callable.receipt = receipt;
    answers.push(checked(names(callable), ['receipt']));

    for (const trap of ['ownKeys', 'getOwnPropertyDescriptor', 'getPrototypeOf']) {
        const handler = {};
        handler[trap] = function () { names({ receipt }); throw receipt; };
        try { names(new Proxy({ total: 31 }, handler)); throw new Error('missing trap exception'); }
        catch (reason) { if (reason !== receipt) throw reason; answers.push(reason.id); }
    }
    const revoked = Proxy.revocable(order, {});
    revoked.revoke();
    try { names(revoked.proxy); throw new Error('missing revoked exception'); }
    catch (reason) { if (!(reason instanceof TypeError)) throw reason; answers.push(true); }

    // Key conversion still belongs to the callback-capable path.
    const key = { toString() { names({ receipt }); return 'total'; } };
    answers.push(Object.hasOwn(order, key), order.propertyIsEnumerable(key));
    key.toString = function () { names({ receipt }); throw receipt; };
    try { Object.hasOwn(order, key); throw new Error('missing key exception'); }
    catch (reason) { if (reason !== receipt) throw reason; answers.push(reason.id); }

    const iterator = invoices(order);
    answers.push(iterator.next(), iterator.next());
    await Promise.resolve(receipt);
    answers.push(checked(names(order), ['2', '10', 'total', 'tax', 'inherited']));
    try { for (const name in order) { if (name === 'tax') throw receipt; } }
    catch (reason) { if (reason !== receipt) throw reason; answers.push(reason.id); }
    return answers;
}
