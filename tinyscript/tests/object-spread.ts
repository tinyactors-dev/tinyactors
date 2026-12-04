export function main() {
    const key = Symbol('label');
    const nested = {x: 4};
    const original = {__proto__: {inherited: 13}, a: 2, [key]: nested, ['__proto__']: 7};
    let calls = 0;
    const source = () => { calls++; return original; };
    const copy = {before: 0, ...source(), a: 3, after: calls};
    if (copy.a !== 3 || copy.after !== 1 || calls !== 1 || copy[key] !== nested) return 1;
    if (copy.inherited !== undefined || copy.__proto__ !== 7 || Object.getPrototypeOf(copy) !== Object.prototype) return 2;
    const keys = Reflect.ownKeys(copy);
    if (keys.length !== 5 || keys[0] !== 'before' || keys[1] !== 'a' || keys[2] !== '__proto__' || keys[3] !== 'after' || keys[4] !== key) return 3;
    const chars = {...'🟢'};
    if (Object.keys(chars).length !== 2 || chars[0].charCodeAt(0) !== 0xd83d || chars[1].charCodeAt(0) !== 0xdfe2) return 4;
    const sparse = [];
    sparse[3900000000] = 9;
    sparse[2] = nested;
    const obj = {...sparse};
    if (obj[2] !== nested || obj[3900000000] !== 9 || Object.hasOwn(obj, 'length') || Object.hasOwn(obj, 1)) return 5;
    const empty = {...null, ...undefined, ...42, ...true, ...1n, ...key, ...source, ...Error('hidden')};
    if (Reflect.ownKeys(empty).length !== 0) return 6;
    if (({...{a: 1}, ...{a: 2}}).a !== 2) return 7;
    return 0;
}
