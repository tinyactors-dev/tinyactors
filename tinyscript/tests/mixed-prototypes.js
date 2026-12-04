function readLength(value) { return value.length; }
function readField(value) { return value.marker; }

function Model() {}
export function main() {
    const source = ["alpha"];
    source[5] = "omega";
    source.marker = 1;
    const r = Object.create(source);
    if (Object.getPrototypeOf(r) !== source || !source.isPrototypeOf(r) || !Array.prototype.isPrototypeOf(r) ||
        Array.isArray(r) || readLength(r) !== 6 || r[5] !== "omega" || !(5 in r) || Object.hasOwn(r,5)) return 1;
    source.length = 1;
    source.marker = 2;
    if (r[5] !== undefined || readLength(r) !== 1 || readField(r) !== 2) return 2;
    Model.prototype = source;
    const built = new Model();
    if (!(built instanceof Array) || !(built instanceof Model) || Object.getPrototypeOf(built) !== source || built[0] !== "alpha") return 13;
    const bridge = {__proto__:r, 1:"bridge"};
    const leaf = [];
    leaf.length = 3;
    if (Object.setPrototypeOf(leaf,bridge) !== leaf || Object.getPrototypeOf(leaf) !== bridge ||
        leaf.__proto__ !== bridge || !r.isPrototypeOf(leaf) || leaf[0] !== "alpha" || leaf[1] !== "bridge") return 3;
    if (leaf.indexOf("alpha") !== 0 || !leaf.includes(undefined) || leaf.at(1) !== "bridge" ||
        String(leaf.concat([])) !== "alpha,bridge," || new Set(leaf).size !== 3) return 4;
    try { Object.setPrototypeOf(source,leaf); return 5; } catch (e) { if (e.name !== "TypeError") return 6; }
    leaf.__proto__ = null;
    if (leaf.push !== undefined || "push" in leaf || leaf.__proto__ !== undefined || leaf[0] !== undefined ||
        Object.getPrototypeOf(leaf) !== null || Object.prototype.isPrototypeOf(leaf)) return 7;
    try { leaf.map(x => x); return 11; } catch (e) { if (e.name !== "TypeError") return 12; }
    Object.setPrototypeOf(leaf,Array.prototype);
    if (leaf.push("restored") !== 4 || leaf[3] !== "restored") return 8;
    const holder = Object.create(null);
    holder.__proto__ = source;
    if (Object.getPrototypeOf(holder) !== null || !Object.hasOwn(holder,"__proto__")) return 9;
    const base = Object.create(null);
    base.kind = "root";
    Object.setPrototypeOf(Array.prototype,base);
    const fresh = [];
    if (fresh.kind !== "root" || Object.getPrototypeOf(fresh) !== Array.prototype || "hasOwnProperty" in fresh) return 10;
    const parentArray = [];
    const child = Object.create(parentArray);
    if (child.policy !== undefined) return 41;
    parentArray.policy = 17;
    if (child.policy !== 17) return 42;
    parentArray.policy = 23;
    if (child.policy !== 23 || child.length !== 0) return 43;
    parentArray.push('updated');
    if (child.length !== 1 || child[0] !== 'updated') return 44;
    return 0;
}
