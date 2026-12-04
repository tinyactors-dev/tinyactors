function makeRef() {
    return new WeakRef({value: 41});
}
function observe(ref: WeakRef<object>) {
    const target = ref.deref();
    return target === undefined ? -1 : Number(target.value);
}
export function* parked():number {
    const ref = makeRef();
    yield 101;
    yield observe(ref);
    yield observe(ref);
    return observe(ref);
}
export function main() {
    const target = {};
    const ref = new WeakRef(target);
    const second = new WeakRef(target);
    if (ref === second || ref.deref() !== target || second.deref() !== target) return 1;
    const refs = new WeakSet([ref, second]);
    if (!refs.has(ref) || !refs.has(second) || typeof ref !== "object" || String(ref) !== "[object WeakRef]") return 2;
    const sym = Symbol("id");
    if (new WeakRef(sym).deref() !== sym || new WeakRef(Symbol.iterator).deref() !== Symbol.iterator) return 3;
    if (new WeakRef(ref).deref() !== ref || Reflect.ownKeys(ref).length !== 0) return 4;
    try { new WeakRef(Symbol.for("registered")); return 5; } catch (e) { if (e.name !== "TypeError") return 6; }
    return 0;
}
