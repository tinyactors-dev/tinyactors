function override() { return "custom"; }

export function main() {
    const inspect = Object.prototype.propertyIsEnumerable;
    if (inspect.name !== 'propertyIsEnumerable' || inspect.length !== 1) return 1;
    const token = Symbol('queue');
    const record = {a: undefined, q: 0};
    if (!record.propertyIsEnumerable('a') || record.propertyIsEnumerable('b')) return 2;
    record['ab'] = false;
    record[token] = 0;
    if (!record.propertyIsEnumerable('ab') || !record.propertyIsEnumerable(token)) return 3;
    const derived = Object.create(record);
    if (derived.propertyIsEnumerable('a') || derived.propertyIsEnumerable(token)) return 4;
    const queue = [];
    queue.length = 10000000;
    queue[9999999] = undefined;
    queue[token] = true;
    if (queue.propertyIsEnumerable(0) || !queue.propertyIsEnumerable('9999999') ||
        !queue.propertyIsEnumerable(token) || queue.propertyIsEnumerable('length')) return 5;
    if (!'🪲'.propertyIsEnumerable(1) || '🪲'.propertyIsEnumerable(2) ||
        '🪲'.propertyIsEnumerable('01') || '🪲'.propertyIsEnumerable('length')) return 6;
    if (Reflect.apply(inspect, 1, ['toString']) || Reflect.apply(inspect, false, [0])) return 7;
    const first = [false].entries().next();
    if (!Reflect.apply(inspect, first, ['value']) || !Reflect.apply(inspect, first, ['done'])) return 8;
    if (Object.prototype.propertyIsEnumerable('propertyIsEnumerable') ||
        globalThis.propertyIsEnumerable('undefined') || Reflect.apply(inspect, inspect, ['name'])) return 9;
    if (typeof queue.propertyIsEnumerable !== 'function' || queue.propertyIsEnumerable !== inspect ||
        'x'['propertyIsEnumerable'] !== inspect) return 10;
    queue.propertyIsEnumerable = undefined;
    if (queue.propertyIsEnumerable !== undefined) return 11;
    try { Reflect.apply(inspect, null, ['x']); return 12; } catch(e) { if(e.name !== 'TypeError') return 13; }
    Object.prototype.propertyIsEnumerable = override;
    const overridden = 'x'.propertyIsEnumerable('0');
    Object.prototype.propertyIsEnumerable = inspect;
    if (overridden !== 'custom' || !'x'.propertyIsEnumerable(0)) return 14;
    return 0;
}
