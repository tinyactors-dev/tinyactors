function same(list, expected) {
    if (list.length !== expected.length) return false;
    for (let i = 0; i < list.length; ++i) if (list[i] !== expected[i]) return false;
    return true;
}

export function main() {
    if (!same('a,b,,c'.split(','), ['a', 'b', '', 'c'])) return 1;
    if (!same('a,b,c'.split(',', 2), ['a', 'b']) || 'a,b'.split(',', 0).length !== 0) return 2;
    if (!same('abc'.split(''), ['a', 'b', 'c']) || !same('abc'.split('', 2), ['a', 'b'])) return 3;
    if (!same('abc'.split(), ['abc']) || !same(''.split(','), ['']) || ''.split('').length !== 0) return 4;
    if (!same('a1b1c'.split(1), ['a', 'b', 'c']) || !same('anullb'.split(null), ['a', 'b'])) return 5;
    if (!same('a::b'.split('::', -1), ['a', 'b']) || !same('🪲'.split(''), ['\ud83e', '\udeb2'])) return 6;
    if ('a-b-c'.replace('-', '+') !== 'a+b-c' || 'a-b-c'.replaceAll('-', '+') !== 'a+b+c') return 7;
    if ('abc'.replace('x', 'y') !== 'abc' || 'abc'.replace('', '_') !== '_abc') return 8;
    if ('abc'.replaceAll('', '_') !== '_a_b_c_' || 'aaa'.replaceAll('aa', 'b') !== 'ba') return 9;
    if ('abc'.replace('b', "[$&|$`|$'|$$|$1|$<x>]") !== "a[b|a|c|$|$1|$<x>]c") return 10;
    if ('x'.replace('x', '$') !== '$' || 'x'.replace('x', 'a$') !== 'a$') return 11;
    if ('1.5'.replace(1.5, 2) !== '2' || 'true'.replaceAll(true, undefined) !== 'undefined') return 12;
    if (String.raw({ raw: ['a', 'b', 'c'] }, 1, 2, 3) !== 'a1b2c' || String.raw({ raw: 'xyz' }, '-') !== 'x-yz') return 13;
    if (String.raw({ raw: { length: 0 } }, 1) !== '' || String.raw({ raw: ['only'] }) !== 'only') return 14;
    try { String.raw({}); return 15; } catch (e) { if (e.name !== 'TypeError') return 16; }
    try { ''.split.call(null, ','); return 17; } catch (e) { if (e.name !== 'TypeError') return 18; }
    try { 'a'.replace(Symbol(), ''); return 19; } catch (e) { if (e.name !== 'TypeError') return 20; }
    const split = ''.split, replaceAll = ''.replaceAll;
    if (split.name !== 'split' || split.length !== 2 || replaceAll.length !== 2 || ''.match.length !== 1) return 21;
    if (String.raw.length !== 1 || String.raw.name !== 'raw') return 22;
    if (!same(Reflect.apply(split, 12321, [2]), ['1', '3', '1'])) return 23;
    return 0;
}
