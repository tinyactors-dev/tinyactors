function Other() {}
function replace(x) { globalThis.TypeError = Other; return x; }

export function main() {
    const classes = [Error, EvalError, RangeError, ReferenceError, SyntaxError, TypeError, URIError];
    const isError = Error.isError;
    for (const E of classes) {
        const proto = E.prototype;
        if (E.length !== 1 || proto.constructor !== E || proto.name !== E.name) return 1;
        if (E !== Error && (Object.getPrototypeOf(E) !== Error || Object.getPrototypeOf(proto) !== Error.prototype)) return 2;
        if (Object.hasOwn(E,'isError') !== (E === Error) || E.isError !== isError) return 3;
        const err = E(17);
        if (!isError(err) || err.message !== '17' || !(err instanceof E) || !(err instanceof Error)) return 4;
        const d = Object.getOwnPropertyDescriptor(proto, 'constructor');
        if (d.value !== E || !d.configurable || !d.writable || d.enumerable) return 5;
        const opt = [];
        opt.cause = undefined;
        const derived = Reflect.construct(E, [undefined,opt], Other);
        if (!isError(derived) || Object.getPrototypeOf(derived) !== Other.prototype || !Object.hasOwn(derived, 'cause')) return 6;
        if (Object.hasOwn(derived,'message') || Object.keys(derived).length !== 0) return 7;
        try { E(Symbol('x')); return 8; } catch (x) { if (!isError(x) || !(x instanceof TypeError)) return 9; }
        const bound = E.bind(null,'bound');
        if (new bound().message !== 'bound') return 10;
    }
    class Gone extends TypeError {}
    const cause = {code:12};
    const e = new Gone('gone', Object.create({cause}));
    if (!isError(e) || !(e instanceof Gone) || e.cause !== cause || e.toString() !== 'TypeError: gone') return 11;
    Other.cause = 73;
    if (new Error('',Other).cause !== 73) return 12;
    const old = Error('write failed'), broken = RangeError('cleanup failed');
    const both = new SuppressedError(broken, old, 'close', {cause:11});
    if (SuppressedError.length !== 3 || !(both instanceof Error) || !isError(both) || both.message !== 'close' ||
        both.error !== broken || both.suppressed !== old || Object.hasOwn(both, 'cause')) return 17;
    for (const k of ['error','suppressed']) {
        const d = Object.getOwnPropertyDescriptor(both,k);
        if (d.enumerable || !d.writable || !d.configurable) return 18;
    }
    const empty = SuppressedError();
    if (!Object.hasOwn(empty,'error') || !Object.hasOwn(empty,'suppressed') || Object.hasOwn(empty,'message') ||
        empty.error !== undefined || empty.suppressed !== undefined) return 19;
    const foreign = Reflect.construct(SuppressedError,[broken,old,'x'],Other);
    if (!isError(foreign) || Object.getPrototypeOf(foreign) !== Other.prototype || foreign.suppressed !== old) return 20;
    const saved = TypeError;
    if (!(TypeError(replace('text')) instanceof saved) || TypeError !== Other) return 13;
    if (!(new TypeError() instanceof Other) || !isError(new saved())) return 14;
    const check = () => 99;
    Error.isError = check;
    if (RangeError.isError({}) !== 99 || isError({})) return 15;
    Object.setPrototypeOf(RangeError, null);
    if (RangeError.isError !== undefined || !isError(RangeError('still an error'))) return 16;
    return 0;
}
