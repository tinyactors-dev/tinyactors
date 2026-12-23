// Each linked image imports its own small frame width, while its bridge must
// still restore the enclosing program and realm before a native or guest call.
export function main() {
    const zero = new Function("receiver,key", "return receiver[key]();");
    const one = new Function("receiver,key,item", "return receiver[key](item);");
    const two = new Function("receiver,key,first,second", "return receiver[key](first,second);");
    const three = new Function("receiver,key,first,second,third", "return receiver[key](first,second,third);");
    const reenter = new Function("callback,receiver", "return callback(receiver);");
    const payments = [4, 7];
    return [zero(payments, "pop"), one(payments, "push", 11),
        two(payments, "slice", 0, 2).join(":"),
        reenter(receipt => one(receipt, "push", 17), payments),
        payments.join(","), three(Math, "max", 4, 9, 6)].join("|");
}
