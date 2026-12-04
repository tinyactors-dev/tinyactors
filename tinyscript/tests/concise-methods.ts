function make(offset: number) {
    const read = 7;
    return {
        value: 3,
        read(step: number) { return read + this.value + step + offset; },
        'pair'(a,b) { return this.read(a) + this.read(b); },
        2() { return this.value; },
        get() { return this; },
        async() { return this; },
        __proto__() { return 11; }
    };
}
export function main() {
    const table = make(1);
    if (table.read(2) !== 13 || table.pair(2, 3) !== 27 || table[2]() !== 3) return 1;
    if (table.get() !== table || table.async() !== table || table.__proto__() !== 11) return 2;
    if (!Object.hasOwn(table, '__proto__') || Object.getPrototypeOf(table) !== Object.prototype) return 3;
    if (table.read === make(1).read || Reflect.apply(table.read, {value:20}, [2]) !== 30) return 4;
    const sym = Symbol('next');
    let calls = 0;
    const key = () => { calls++; return sym; };
    const source = {[key()]() { return this; }, [(() => 'offset')()]() { return calls; }};
    if (calls !== 1 || source[sym]() !== source || source.offset() !== 1) return 5;
    const rec = {n: 2, next(){return {done: this.n === 0, value: this.n};}};
    if (rec.next().value !== 2 || rec.next().done !== false) return 6;
    return 0;
}
