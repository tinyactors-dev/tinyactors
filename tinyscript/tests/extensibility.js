function change(object, key) { object[key] = 9; }
function rejected(job) { try { job(); return false; } catch (e) { return e.name === 'TypeError'; } }

export function main() {
    const defaults = {timeout: 30};
    const session = {id: 1, generation: 1, online: true};
    Object.setPrototypeOf(session, defaults);
    const stop = Object.preventExtensions;
    if (!Object.isExtensible(session) || stop(session) !== session || Reflect.isExtensible(session)) return 1;
    session.generation = 2;
    if (session.generation !== 2 || !rejected(() => change(session, 'timeout')) || session.timeout !== 30) return 2;
    if (Object.setPrototypeOf(session, defaults) !== session || !rejected(() => Object.setPrototypeOf(session, null))) return 3;
    if (!Reflect.setPrototypeOf(session, defaults) || Reflect.setPrototypeOf(session, null)) return 13;
    defaults.timeout = 9;
    if (session.timeout !== 9 || !rejected(() => { session.__proto__ = null; })) return 4;
    const queue = [1,,3];
    if (!Reflect.preventExtensions(queue) || Object.isExtensible(queue)) return 5;
    queue[0] = 8;
    queue.length = 5;
    if (queue[0] !== 8 || queue.length !== 5 || !rejected(() => change(queue, 1)) || !rejected(() => queue.push(1))) return 6;
    if (!rejected(() => change(queue, 'foo')) || queue.length !== 5) return 7;
    const reflected = Reflect.preventExtensions;
    if (Object.preventExtensions(0) !== 0 || Object.isExtensible(null) || !rejected(() => reflected(1))) return 8;
    const set = new Set();
    if (!Reflect.preventExtensions(set) || Object.isExtensible(set)) return 9;
    set.add(3);
    if (!set.has(3)) return 10;
    const f = function() {};
    if (stop(f) !== f || Object.isExtensible(f) || !rejected(() => change(f, 'extra'))) return 11;
    const box = Object('go');
    stop(box);
    if (box[0] !== 'g' || !rejected(() => change(box, 'name'))) return 12;
    return 0;
}
