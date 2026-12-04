function add(x: any, y: any) { return x + y; }
function product(x, y) { return x * y; }
function second(x, y) { return y; }
function receiver() { return this; }
function apply(fn: Function, x: any, y: any) { return fn(x, y); }
function record(o: any, value: any) {
    o.log = o.log + value;
    return value;
}

export function main() {
    const handlers = { getReceiver: receiver, multiply: product, add };
    const f = handlers.getReceiver;
    if (handlers.getReceiver() !== handlers || handlers["getReceiver"]() !== handlers) return 1;
    if (f() !== undefined || typeof f !== "function") return 2;
    if (handlers.multiply(6n, 7n) !== 42n || handlers.multiply("6", 7) !== 42) return 3;
    if (handlers.add("value", 42) !== "value42") return 4;
    const methods = [second, product];
    if (methods[0](1) !== undefined || apply(methods[1], 6, 7) !== 42) return 5;
    const keys = new Map();
    keys.set(f, 17);
    if (keys.get(receiver) !== 17 || keys.has(add)) return 6;
    const o = {log: ""};
    if (second(record(o, "a"), record(o, "b"), record(o, "c")) !== "b" || o.log !== "abc") return 7;
    const chosen = o.log === "abc" ? product : second;
    const alias = chosen;
    if (alias(6, 7) !== 42 || alias(2n, 3n) !== 6n) return 8;
    if (!handlers.hasOwnProperty("multiply")) return 9;
    return 0;
}
