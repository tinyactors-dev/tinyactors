// A renderer-sized run of 71 literals: every bucket and every position must dispatch correctly.
function orderField(key) {
    switch (key) {
    case 'id': return 0;
    case 'sku': return 1;
    case 'name': return 2;
    case 'price': return 3;
    case 'amount': return 4;
    case 'quantity': return 5;
    case 'currency': return 6;
    case 'discount': return 7;
    case 'subtotal': return 8;
    case 'total': return 9;
    case 'tax': return 10;
    case 'status': return 11;
    case 'created': return 12;
    case 'updated': return 13;
    case 'customer': return 14;
    case 'email': return 15;
    case 'phone': return 16;
    case 'address': return 17;
    case 'city': return 18;
    case 'region': return 19;
    case 'country': return 20;
    case 'postalCode': return 21;
    case 'shipping': return 22;
    case 'billing': return 23;
    case 'payment': return 24;
    case 'invoice': return 25;
    case 'receipt': return 26;
    case 'refund': return 27;
    case 'tracking': return 28;
    case 'carrier': return 29;
    case 'method': return 30;
    case 'reference': return 31;
    case 'notes': return 32;
    case 'items': return 33;
    case 'warehouse': return 34;
    case 'inventory': return 35;
    case 'reserved': return 36;
    case 'fulfilled': return 37;
    case 'delivered': return 38;
    case 'cancelled': return 39;
    case 'authorized': return 40;
    case 'captured': return 41;
    case 'settled': return 42;
    case 'refunded': return 43;
    case 'returned': return 44;
    case 'exchanged': return 45;
    case 'coupon': return 46;
    case 'promotion': return 47;
    case 'gift': return 48;
    case 'message': return 49;
    case 'locale': return 50;
    case 'timezone': return 51;
    case 'channel': return 52;
    case 'campaign': return 53;
    case 'source': return 54;
    case 'session': return 55;
    case 'checkout': return 56;
    case 'subscription': return 57;
    case 'renewal': return 58;
    case 'interval': return 59;
    case 'trial': return 60;
    case 'plan': return 61;
    case 'metadata': return 62;
    case 'tags': return 63;
    case 'priority': return 64;
    case 'fraud': return 65;
    case 'review': return 66;
    case 'approval': return 67;
    case 'merchant': return 68;
    case 'account': return 69;
    case 'balance': return 70;
    default: return -1;
    }
}

export function main() {
    const fields = ['id', 'sku', 'name', 'price', 'amount', 'quantity', 'currency', 'discount',
        'subtotal', 'total', 'tax', 'status', 'created', 'updated', 'customer', 'email', 'phone',
        'address', 'city', 'region', 'country', 'postalCode', 'shipping', 'billing', 'payment',
        'invoice', 'receipt', 'refund', 'tracking', 'carrier', 'method', 'reference', 'notes',
        'items', 'warehouse', 'inventory', 'reserved', 'fulfilled', 'delivered', 'cancelled',
        'authorized', 'captured', 'settled', 'refunded', 'returned', 'exchanged', 'coupon',
        'promotion', 'gift', 'message', 'locale', 'timezone', 'channel', 'campaign', 'source',
        'session', 'checkout', 'subscription', 'renewal', 'interval', 'trial', 'plan', 'metadata',
        'tags', 'priority', 'fraud', 'review', 'approval', 'merchant', 'account', 'balance'];
    for (let index = 0; index < fields.length; index++) {
        if (orderField(fields[index]) !== index) throw new Error('literal field ' + index);
        if (orderField(('order:' + fields[index]).slice(6)) !== index)
            throw new Error('runtime field ' + index);
        if (orderField(fields[index] + '!') !== -1) throw new Error('unknown field ' + index);
    }
    if (orderField('') !== -1 || orderField('a') !== -1 ||
        orderField('a-field-longer-than-the-table') !== -1 || orderField(1) !== -1)
        throw new Error('out-of-range field');
    return fields.length;
}
