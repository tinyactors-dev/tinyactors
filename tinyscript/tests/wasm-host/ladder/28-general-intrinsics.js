// Array-handle lengths and numeric updates skip the general bridge; coercions still run guest
// getters and preserve their throws, BigInts and postfix negative zero.
export function main() {
    const events = [];
    const arrays = [[], [10, 20], new Array(1000)];
    arrays[1].length = 1;
    Object.defineProperty(arrays[1], 'length', { writable: false });
    const lengths = arrays.map(array => array.length);
    let zero = -0;
    const previous = zero++;
    let infinite = Infinity;
    let invalid = NaN;
    let count = 41n;
    const oldCount = count++;
    let converted = {
        get valueOf() {
            events.push('get');
            return () => { events.push('call'); return 8; };
        },
    };
    const oldConverted = converted--;
    let rejected = { valueOf() { events.push('throw'); throw { code: 'payment-declined' }; } };
    let caught;
    try { ++rejected; }
    catch (error) { caught = error.code; }
    const proxy = new Proxy(arrays[2], {
        get(target, key) { events.push(String(key)); return key === 'length' ? 9 : Reflect.get(target, key); },
    });
    return {
        lengths, previousWasNegativeZero: Object.is(previous, -0), zero,
        infinite: String(++infinite), invalid: String(--invalid),
        oldCount: String(oldCount), count: String(count), oldConverted, converted,
        caught, proxyLength: proxy.length, events,
    };
}
