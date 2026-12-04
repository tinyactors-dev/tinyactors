function read(value: any) { return value?.connection.session?.id; }
function field(value: any, key: any, arg: any) { return value?.[key()]?.(arg()); }
export function main() {
    let calls = 0, keys = 0, args = 0, gets = 0;
    const target = {id: 4, connection: {session: {id: 7}}, run(n: number) { return this.id + n; }};
    const select = (v: any) => { ++calls; return v; };
    const key = () => { ++keys; return "run"; };
    const arg = () => { ++args; return 3; };
    if (read(null) !== undefined || read(target) !== 7) return 1;
    try { read({}); return 2; } catch (e) { if (e.name !== "TypeError") return 3; }
    if (field(select(null), key, arg) !== undefined || keys || args || calls !== 1) return 4;
    if (field(select(target), key, arg) !== 7 || keys !== 1 || args !== 1 || calls !== 2) return 5;
    Object.defineProperty(target, "handler", {get() { ++gets; return this.run; }});
    if (target.handler?.(arg()) !== 7 || gets !== 1 || args !== 2) return 6;
    if (((target?.handler))?.(arg()) !== 7 || gets !== 2 || args !== 3) return 7;
    if ((target?.[key()])(arg()) !== 7 || keys !== 2 || args !== 4) return 8;
    if (target.absent?.(arg()) !== undefined || args !== 4) return 9;
    try { target.id?.(arg()); return 10; } catch (e) { if (e.name !== "TypeError" || args !== 5) return 11; }
    try { (select(null)?.run)(arg()); return 12; } catch (e) { if (e.name !== "TypeError" || args !== 6) return 13; }
    let missing: any = null;
    if (!(delete missing?.[key()]) || keys !== 2 || !(delete (missing?.x.y))) return 14;
    if (!(delete target?.connection.session.id) || read(target) !== undefined) return 15;
    if ((missing?.id ?? 17) !== 17 || (0)?.toString() !== "0") return 16;
    try { (missing?.connection).session; return 17; } catch (e) { if (e.name !== "TypeError") return 18; }
    class Parent { f() { return this.id; } }
    class Child extends Parent { value() { return (super.f)?.(); } }
    const child = new Child();
    child.id = 19;
    if (child.value() !== 19) return 19;
    if (typeof Number?.isFinite !== "function" || !Number.isFinite?.(8)) return 20;
    return 0;
}
