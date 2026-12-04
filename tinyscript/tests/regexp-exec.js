// RegExp.prototype.exec on the backtracking engine: captures, named groups, indices, lastIndex with
// g and y, the flag getters and toString.
function same(left, right) { return JSON.stringify(left) === JSON.stringify(right); }

export function main() {
    const date = /(?<year>\d{4})-(?<month>\d\d)(?:-(\d\d))?/d;
    const found = date.exec('on 2024-05 and');
    if (!found || found.index !== 3 || found.input !== 'on 2024-05 and' || found.length !== 4) return 1;
    if (found[0] !== '2024-05' || found[1] !== '2024' || found[2] !== '05' || found[3] !== undefined) return 2;
    if (found.groups.year !== '2024' || found.groups.month !== '05' || Object.getPrototypeOf(found.groups) !== null) return 3;
    if (!same(found.indices[0], [3, 10]) || found.indices[3] !== undefined || !same(found.indices.groups.month, [8, 10])) return 4;
    if (!Array.isArray(found) || !same(Object.keys(found), ['0', '1', '2', '3', 'index', 'input', 'groups', 'indices'])) return 5;
    if (/x/.exec('abc') !== null || /(a)|b/.exec('b')[1] !== undefined || /a/.exec('a').groups !== undefined) return 6;
    if (/a/.exec('a').indices !== undefined) return 7;

    const words = /\w+/g;
    if (words.exec('ab cd')[0] !== 'ab' || words.lastIndex !== 2) return 8;
    if (words.exec('ab cd')[0] !== 'cd' || words.lastIndex !== 5) return 9;
    if (words.exec('ab cd') !== null || words.lastIndex !== 0) return 10;
    words.lastIndex = 99;
    if (words.exec('ab') !== null || words.lastIndex !== 0) return 11;

    const sticky = /b/y;
    if (sticky.exec('ab') !== null || sticky.lastIndex !== 0) return 12;
    sticky.lastIndex = 1;
    if (sticky.exec('ab')[0] !== 'b' || sticky.lastIndex !== 2) return 13;
    const plain = /b/;
    plain.lastIndex = 5;
    if (plain.exec('ab').index !== 1 || plain.lastIndex !== 5) return 14;

    if (/(a)\1/.exec('xaa').index !== 1 || /(?<=\$)\d+/.exec('cost $42')[0] !== '42') return 15;
    if (/a.c/s.exec('a\nc')[0] !== 'a\nc' || /a.c/.exec('a\nc') !== null || /^b/m.exec('a\nb').index !== 2) return 16;
    if (/\u{1F34F}/u.exec('x🍏').index !== 1 || /[^x]/u.exec('🍏')[0] !== '🍏' || /ABC/i.exec('xabc').index !== 1) return 17;
    if (/(?<n>a)|(?<n>b)/.exec('b').groups.n !== 'b') return 18;

    const all = /a/dgimsuy;
    if (!all.global || !all.ignoreCase || !all.multiline || !all.dotAll || !all.unicode || !all.sticky || !all.hasIndices) return 19;
    if (all.unicodeSets || all.flags !== 'dgimsuy' || /a/v.flags !== 'v' || !/a/v.unicodeSets) return 20;
    if (/a/.global !== false || RegExp.prototype.global !== undefined || RegExp.prototype.sticky !== undefined) return 21;
    const getter = Object.getOwnPropertyDescriptor(RegExp.prototype, 'global').get;
    try { getter.call({}); return 22; } catch (e) { if (!(e instanceof TypeError)) return 23; }
    try { RegExp.prototype.exec.call({}, 'a'); return 24; } catch (e) { if (!(e instanceof TypeError)) return 25; }

    if (String(/a\/b/gi) !== '/a\\/b/gi' || /x/y.toString() !== '/x/y') return 26;
    if (RegExp.prototype.toString.call({source: 'p', flags: 'q'}) !== '/p/q') return 27;
    return 0;
}
