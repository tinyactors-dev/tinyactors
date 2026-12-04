function Other() {}
export function main() {
    const A = AggregateError, first = new Error('one'), second = {}, inputs = [first, second];
    const error = A(inputs,'many',{cause:first});
    if (A.length !== 2 || !Error.isError(error) || !(error instanceof A) || !(error instanceof Error) ||
        error.message !== 'many' || error.cause !== first || error.errors === inputs || error.errors.length !== 2 ||
        error.errors[0] !== first || error.errors[1] !== second) return 1;
    const d = Object.getOwnPropertyDescriptor(error,'errors');
    if (!d.configurable || !d.writable || d.enumerable || d.value !== error.errors) return 2;
    const set = new Set([3,5]), map = new Map([[7,8]]);
    if (A('a🪲').errors.length !== 2 || A('a🪲').errors[1] !== '🪲' || A(set).errors[1] !== 5 ||
        A(map).errors[0][1] !== 8 || A(inputs.values()).errors[0] !== first) return 3;
    let takes = 0, calls = 0, reads = 0;
    const cursor = {next() {
        calls++;
        if (this !== cursor) throw 11;
        this.next = () => { throw 12; };
        if (calls === 3) return {done:true, get value(){ throw 13; }};
        return {done:false, get value(){ reads++; return calls; }};
    }};
    const src = {[Symbol.iterator]() { if(this !== src) throw 14; takes++; return cursor; }};
    const foreign = Reflect.construct(A,[src,'custom'],Other);
    if (!Error.isError(foreign) || Object.getPrototypeOf(foreign) !== Other.prototype || takes !== 1 || calls !== 3 ||
        reads !== 2 || foreign.errors.length !== 2 || foreign.errors[1] !== 2) return 4;
    for (const bad of [null, undefined, {}, 3, {[Symbol.iterator](){return 42;}},
        {[Symbol.iterator](){return {next(){return 'bad';}};}}]) {
        try { A(bad); return 5; } catch(e) { if (!(e instanceof TypeError)) return 6; }
    }
    const broken = {[Symbol.iterator]() { throw first; }};
    try { A(broken); return 7; } catch(e) { if (e !== first) return 8; }
    const muted = [41]; muted[Symbol.iterator] = undefined;
    try { A(muted); return 9; } catch(e) { if (!(e instanceof TypeError)) return 10; }
    let stage = 0;
    const source = {[Symbol.iterator]() { stage = 2; return [11].values(); }};
    const parent = {get cause() { if (this !== opts || stage !== 0) throw 21; stage = 1; return 73; }};
    const opts = Object.create(parent);
    const grouped = A(source, undefined, opts);
    if (stage !== 2 || grouped.cause !== 73 || grouped.errors[0] !== 11) return 16;
    stage=0;
    const plain = new TypeError('bad', opts);
    if (stage !== 1 || plain.cause !== 73 || Object.keys(plain).length !== 0) return 17;
    stage=0;
    try { A(source,'broken',{get cause(){throw first;}}); return 18; }
    catch (e) { if (e !== first || stage !== 0) return 19; }
    const bound = A.bind(null, new Set([42]));
    if (new bound('group').errors[0] !== 42) return 15;
    return 0;
}

export function parked() {
    let calls = 0;
    const inputs = {[Symbol.iterator]() {
        return { next() {
            if (++calls > 2) return {done:true};
            return {done:false, value: Date.now()};
        }};
    }};
    const e = new AggregateError(inputs, 'jobs', {get cause(){return Date.now();}});
    return e.cause + e.errors[0] + e.errors[1];
}
