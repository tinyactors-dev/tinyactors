function windowOf(value: unknown, start: unknown, end: unknown) {
    return value.slice(start, end);
}
function pick(value: unknown, name: unknown) {
    return value[name];
}
export function main() {
    const text = 'a\ud83d\ude80 z';
    if (windowOf(text, 1, 3) !== '🚀') return 1;
    const slice = text.slice;
    if (slice !== pick('second', 'slice') || slice.name !== 'slice' || slice.length !== 2) return 2;
    if (Reflect.apply(slice, 12345, [1, 4]) !== '234') return 3;
    if (Reflect.apply(slice, [10, 20], [3]) !== '20') return 4;
    if (pick(text, 1) !== '\ud83d' || pick(text, '2') !== '\ude80' || pick(text, 'length') !== 5) return 5;
    if (pick(text, '01') !== undefined || pick(text,-1) !== undefined || pick(text,5) !== undefined) return 6;
    if (!Object.hasOwn(text, 'length') || !Object.hasOwn(text, 0) || Object.hasOwn(text, 'slice')) return 7;
    const methods = [text.at, text.codePointAt, text.charAt, text.charCodeAt];
    if (Reflect.apply(methods[0], text, [-1]) !== 'z' || Reflect.apply(methods[1], text, [1]) !== 0x1f680) return 8;
    if (Reflect.apply(methods[2], true, [2]) !== 'u' || Reflect.apply(methods[3], 12, [1]) !== 50) return 9;
    if (Reflect.apply(text.endsWith, 'abc', ['b', 2]) !== true || text.startsWith.length !== 1) return 10;
    if (Reflect.apply(text.trimStart, '  z  ', []) !== 'z  ' || text.trim.length !== 0) return 11;
    if (windowOf({slice:function(a,b){return this.x + a + b;}, x:3}, 4, 5) !== 12) return 12;
    try { slice(0, 1); return 13; } catch (e) { if (e.name !== 'TypeError') return 14; }
    return 0;
}
