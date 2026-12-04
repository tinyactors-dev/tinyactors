function row() { return {a:1, b:2, c:3, d:4, e:5, f:6, g:7, h:8}; }

export function main() {
    const locked = row(), peer = row();
    const hidden = Symbol('hidden');
    Object.defineProperty(locked,hidden,{value:3,configurable:true,writable:true});
    const seal = Object.seal;
    if (seal(locked) !== locked || !Object.isSealed(locked) || Object.isFrozen(locked)) return 1;
    locked.h = 9;
    if (locked.h !== 9 || Reflect.deleteProperty(locked,hidden) || Reflect.set(locked,'extra',1)) return 2;
    if (Object.freeze(locked) !== locked || !Object.isFrozen(locked) || Reflect.set(locked,hidden,4)) return 3;
    if (Object.getOwnPropertyDescriptor(locked,hidden).enumerable) return 4;
    peer.h = 11;
    if (peer.h !== 11 || !Object.isExtensible(peer)) return 5;
    const shaped = row();
    Object.freeze(shaped);
    if (!Object.isFrozen(shaped) || shaped.h !== 8 || Reflect.set(shaped,'h',7)) return 6;
    const copy = {...shaped};
    copy.h = 21;
    if (copy.h !== 21) return 7;
    const a = [1,,3];
    Object.seal(a);
    if (Object.isFrozen(a) || !Reflect.set(a,0,9) || Reflect.set(a,1,6) || Reflect.deleteProperty(a,2)) return 8;
    a.length=5;
    Object.freeze(a);
    if (!Object.isFrozen(a) || a[0] !== 9 || a.length !== 5 || Reflect.set(a,'length',4)) return 9;
    const f = function() {}, box = Object('go');
    Object.freeze(f);
    Object.freeze(box);
    if (!Object.isFrozen(f) || !Object.isFrozen(box) || box[1] !== 'o') return 10;
    const nested = {child: {}};
    Object.freeze(nested);
    if (!Object.isExtensible(nested.child)) return 11;
    const map = new Map();
    Object.freeze(map);
    map.set(3,5);
    if (!Object.isFrozen(map) || map.get(3) !== 5 || !Object.isFrozen(2) || Object.seal(null) !== null) return 12;
    const dense = [3,4,5];
    Object.freeze(dense);
    if (!Object.isFrozen(dense) || Reflect.set(dense,1,99) || dense[1] !== 4) return 13;
    return 0;
}
