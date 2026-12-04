export function main() {
    const boxed = new String('x🪲');
    const sym = Symbol('extra');
    if (typeof boxed !== 'object' || Object(boxed) !== boxed || boxed === Object('x🪲')) return 1;
    if (new String(undefined).valueOf() !== 'undefined' || (new String).toString() !== '') return 2;
    if (boxed.length !== 3 || boxed[0] !== 'x' || boxed['1'] !== '\ud83e' || boxed[2] !== '\udeb2') return 3;
    if (!(1 in boxed) || '03' in boxed || !boxed.hasOwnProperty('2') || !boxed.propertyIsEnumerable(0)) return 4;
    if (boxed.propertyIsEnumerable('length') || Object.getPrototypeOf(boxed) !== String.prototype) return 5;
    try { boxed[1] = 'a'; return 6; } catch (e) { if(e.name !== 'TypeError') return 7; }
    try { boxed.length = 5; return 8; } catch (e) { if(e.name !== 'TypeError') return 9; }
    boxed[7] = true; boxed.foo = 12; boxed[sym] = 8; boxed['-0'] = 4;
    const keys = Reflect.ownKeys(boxed);
    if (keys.length !== 8 || keys[0] !== '0' || keys[3] !== '7' || keys[4] !== 'length' ||
        keys[5] !== 'foo' || keys[6] !== '-0' || keys[7] !== sym) return 10;
    const cloned = {...boxed};
    cloned[0] = 'y';
    if (cloned[0] !== 'y' || cloned[2] !== '\udeb2' || cloned[sym] !== 8) return 11;
    const inherited = Object.create(boxed);
    if (inherited[0] !== 'x' || Object.hasOwn(inherited, 0) || !(0 in inherited)) return 12;
    try { inherited['0'] = 'a'; return 13; } catch(e) { if (e.name !== 'TypeError') return 14; }
    if (String(boxed) !== 'x🪲' || JSON.stringify([boxed, Object('z')]) !== '["x🪲","z"]') return 15;
    if (JSON.stringify({name: 42, other: 2}, [Object('name')], Object(' ')) !== '{\n "name": 42\n}') return 16;
    try { new String(Symbol('s')); return 17; } catch(e) { if (e.name !== 'TypeError') return 18; }
    Object.setPrototypeOf(boxed, null);
    if (Reflect.apply(String.prototype.valueOf, boxed, []) !== 'x🪲' ||
        Reflect.apply(Object.prototype.toString, boxed, []) !== '[object String]') return 19;
    if (Object('A')[-0] !== 'A' || Object('A')['-0'] !== undefined) return 20;
    const push = [].push, pop = [].pop;
    try { Reflect.apply(push, boxed, ['extra']); return 21; } catch(e) { if(e.name !== 'TypeError') return 22; }
    if (boxed[3] !== 'extra' || boxed.length !== 3) return 23;
    try { Reflect.apply(pop, boxed, []); return 24; } catch(e) { if(e.name !== 'TypeError') return 25; }
    const chain = [];
    Object.setPrototypeOf(chain, boxed);
    const child = Object.create(chain);
    if (chain[1] !== '\ud83e' || child[2] !== '\udeb2' || !(0 in chain)) return 26;
    try { Reflect.apply(push, chain, [4]); return 27; } catch(e) { if(e.name !== 'TypeError') return 28; }
    if (chain.length !== 0 || Object.hasOwn(chain, 0)) return 29;
    return 0;
}
