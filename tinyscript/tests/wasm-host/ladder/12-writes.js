// Writes to an order's fields and its line items, on each side of the runtime's direct paths: a
// plain record and a dense array take them; a frozen order, a sealed list, a computed or numeric
// name, __proto__, holes and a setter defined part way through take the general form.
'use strict';

function stamp(order, field, value) { order[field] = value; return order; }
function put(items, index, item) { items[index] = item; return items.length; }

export function main() {
    const order = { id: 'ord-1', total: 0 };
    stamp(order, 'status', 'paid');
    stamp(order, 'total', 42);
    stamp(order, '7', 'numeric');
    const errors = [];
    const frozen = Object.freeze({ id: 'ord-2', status: 'open' });
    try { stamp(frozen, 'status', 'paid'); } catch (error) { errors.push(error.constructor.name); }
    const parent = Object.defineProperty({}, 'region', { value: 'eu', writable: false });
    const child = Object.create(parent);
    try { stamp(child, 'region', 'us'); } catch (error) { errors.push(error.constructor.name); }
    const proto = { kind: 'refund' };
    stamp(order, '__proto__', proto);

    const items = [];
    for (let i = 0; i < 20; i++) put(items, i, 'sku-' + i);
    put(items, 3, 'replaced');
    put(items, 25, 'far');
    const sealed = Object.seal(['a', 'b']);
    put(sealed, 0, 'A');
    try { put(sealed, 2, 'c'); } catch (error) { errors.push(error.constructor.name); }
    const fixed = Object.freeze(['x']);
    try { put(fixed, 0, 'y'); } catch (error) { errors.push(error.constructor.name); }

    let audited = 0;
    Object.defineProperty(Object.prototype, 'note', { set(value) { audited += value.length; }, configurable: true });
    stamp(order, 'note', 'late');
    const tracked = [];
    Object.defineProperty(tracked, 0, { set(value) { audited += value; }, configurable: true });
    put(tracked, 0, 100);
    delete Object.prototype.note;

    return {
        order: Object.keys(order), total: order.total, kind: order.kind, numeric: order[7],
        items: items.length, third: items[3], hole: 22 in items, sealed, errors, audited, frozen: frozen.status,
    };
}
