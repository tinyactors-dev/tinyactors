// Ordinary shadow slots may disappear only when no value survives a collecting call.
// Run with --stress 1: later writes, branch joins, loop edges, catches and compiled reentry
// must still keep their references, including operands that outlive their source local read.
function issue(id) {
    return { id, note: `receipt-${id}`, lines: [{ quantity: id + 1 }] };
}

function fresh(id) {
    const receipt = issue(id);
    return receipt.id;
}

function churn(id) {
    let receipt = issue(id);
    for (let index = 0; index < 12; ++index) receipt = issue(receipt.id + 1);
    return receipt.id;
}

function interrupted(receipt) {
    churn(100);
    throw { note: receipt.note };
}

function joined(choose) {
    let receipt = issue(20);
    try {
        if (choose) {
            receipt = issue(30);
        } else {
            receipt = issue(40);
        }
        interrupted(receipt);
        receipt = issue(50); // This write must not dominate the catch's read.
    } catch (error) {
        churn(200);
        return [receipt.note, error.note];
    }
}

function replaced() {
    let receipt = issue(60);
    churn(300);
    const before = receipt.note;
    receipt = issue(70);
    churn(400);
    return [before, receipt.note];
}

export function main() {
    const receipt = issue(80);
    const pending = [receipt, churn(500)];
    const callback = [1, 2, 3].map(id => {
        const held = issue(id);
        return [held.note, churn(id), held.lines[0].quantity];
    });
    return [fresh(10), joined(true), joined(false), replaced(), pending[0].note, callback];
}
