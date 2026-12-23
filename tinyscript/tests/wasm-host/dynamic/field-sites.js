// Calls and resumptions cross module boundaries while reading the same static names
// in different shapes and prototype chains.
function read(order) { return order.total; }

export function main() {
    const quote = new Function('order', 'return order.total;');
    const discounted = new Function('order', 'return order.fee - 2;');
    const cross = new Function('read', 'order', 'return order.total + read(order) + order.total;');
    const first = { id: 'invoice', total: 11, fee: 1 };
    const second = { total: 19, fee: 2, id: 'subscription' };
    const answers = [];
    for (let i = 0; i < 12; ++i) {
        answers.push(quote(first), discounted(second), cross(read, first), read(second));
        first.total += 1;
        second.total += 2;
    }
    const suspended = new Function('return function* quotes(order) { yield order.total; yield order.total; };')();
    const iterator = suspended(first);
    answers.push(iterator.next());
    Object.defineProperty(first, 'total', { get() { return 73; }, configurable: true });
    answers.push(iterator.next(), quote(first), read(first));
    delete first.total;
    Object.setPrototypeOf(first, { total: 79 });
    answers.push(quote(first), cross(read, first));
    return answers;
}
