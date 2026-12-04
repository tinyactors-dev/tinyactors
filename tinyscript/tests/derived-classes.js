let calls = 0;
class Base { constructor(n) { this.n=n; this.target=new.target; calls++; } read() { return this.n; } static identify() { return this; } }
class Child extends Base { constructor(n) { const go = () => super(n+1); go(); this.extra=1; } }
class Leaf extends Child {}
export function main() {
    const leaf = new Leaf(8);
    if (leaf.n !== 9 || leaf.target !== Leaf || leaf.read() !== 9 || leaf.extra !== 1) return 1;
    if (!(leaf instanceof Base) || !(leaf instanceof Child) || !(leaf instanceof Leaf) || calls !== 1) return 2;
    class Double extends Base { constructor(){ super(1); super(2); } }
    let count = 0;
    try { new Double(); } catch(e) { if (e.name === 'ReferenceError' && calls === 3) count++; }
    class Early extends Base { constructor(){ this.x=1; super(1); } }
    try { new Early(); } catch(e) { if (e.name === 'ReferenceError') count++; }
    class No extends Base { constructor(){} }
    try { new No(); } catch(e) { if (e.name === 'ReferenceError') count++; }
    class Bad extends Base { constructor(){ return 1; } }
    try { new Bad(); } catch(e) { if (e.name === 'TypeError') count++; }
    class Good extends null { constructor(){ return {ok:1}; } }
    if (Object.getPrototypeOf(Good.prototype)!==null || (new Good()).ok!==1) return 3;
    class Null extends null {}
    try { new Null(); } catch(e) { if (e.name === 'TypeError') count++; }
    if (count !== 5) return 10 + count;
    if (Object.getPrototypeOf(Leaf) !== Child || Object.getPrototypeOf(Leaf.prototype) !== Child.prototype ||
        Leaf.identify() !== Leaf) return 20;
    class ArrayList extends Array {}
    const list = new ArrayList(4,5);
    if (!Array.isArray(list) || list.length !== 2 || list[1] !== 5 || !(list instanceof ArrayList)) return 21;
    class Delayed extends Base {
        constructor() { const target = () => this; super(5); return {target}; }
    }
    const delayed = new Delayed();
    if (delayed.target().n !== 5 || delayed.target().target !== Delayed) return 22;
    const indirect = Reflect.construct(Child, [7], Leaf);
    if (indirect.n !== 8 || indirect.target !== Leaf || !(indirect instanceof Leaf)) return 23;
    class Finally extends Base { constructor() { try { return 7; } finally { return {done:true}; } } }
    if ((new Finally()).done !== true) return 24;
    let read = 0;
    function select() { read++; return Base; }
    const Chosen = class extends select() {};
    if (read !== 1 || (new Chosen(10)).n !== 10) return 25;
    class Waiting extends Base { constructor() { const load = () => this; try { load(); } catch (e) { if (e.name !== 'ReferenceError') return {}; } super(9); } }
    if ((new Waiting()).n !== 9) return 26;
    return 0;
}
