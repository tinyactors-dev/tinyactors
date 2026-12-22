// A nullish optional chain carries undefined through a value branch. The carried value is still
// at the pre-branch operand height, both alone and above pending expression operands after resume.
async function receipt(order) {
    await 0;
    return order?.total;
}

async function labelledReceipt(order) {
    await 0;
    return 'receipt:' + order?.total;
}

async function pricedReceipt(order) {
    await 0;
    return 100 + (10 + order?.total);
}

function* receiptSteps(order) {
    yield 'ready';
    return order?.total;
}

function* pricedReceiptSteps(order) {
    yield 'ready';
    return 100 + (10 + order?.total);
}

async function inspectReceipt(label, order) {
    console.log(label, 'plain', await receipt(order));
    console.log(label, 'labelled', await labelledReceipt(order));
    console.log(label, 'priced', await pricedReceipt(order));
    const plain = receiptSteps(order);
    console.log(label, 'generator', plain.next().value, plain.next().value);
    const priced = pricedReceiptSteps(order);
    console.log(label, 'generator-priced', priced.next().value, priced.next().value);
}

await inspectReceipt('null', null);
await inspectReceipt('undefined', undefined);
await inspectReceipt('paid', { total: 37 });
await inspectReceipt('free', { total: 0 });
await inspectReceipt('unpriced', { total: undefined });
