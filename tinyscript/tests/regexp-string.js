// RegExp's string methods on the backtracking engine, and String's methods that reach them.
function same(left, right) { return JSON.stringify(left) === JSON.stringify(right); }

export function main() {
    const prices = /\$(\d+)/;
    if (!same('a $3 b $14'.match(prices), ['$3', '3']) || 'a $3'.match(prices).index !== 2) return 1;
    if (!same('a $3 b $14'.match(/\$\d+/g), ['$3', '$14']) || 'abc'.match(/x/g) !== null || 'abc'.match(/x/) !== null) return 2;
    if (!same('ab'.match(/(?:)/g), ['', '', '']) || !same('🍏🍏'.match(/(?:)/gu).length, 3) || '🍏'.match(/(?:)/g).length !== 3) return 3;
    const words = /\w+/g;
    words.lastIndex = 3;
    if (!same(words[Symbol.match]('ab cd'), ['ab', 'cd']) || words.lastIndex !== 0) return 4;
    const sticky = /a/gy;
    if (!same('aab'.match(sticky), ['a', 'a']) || !same('baa'.match(sticky), null)) return 5;

    const term = /b/g;
    term.lastIndex = 2;
    if ('abc'.search(term) !== 1 || term.lastIndex !== 2 || 'abc'.search(/x/) !== -1) return 6;
    if (RegExp.prototype[Symbol.search].call(/c/y, 'abc') !== -1) return 7;

    const counter = /o/g;
    if (!RegExp.prototype.test.call(counter, 'foo') || counter.lastIndex !== 2) return 8;
    if (!counter.test('foo') || counter.lastIndex !== 3 || counter.test('foo') || counter.lastIndex !== 0) return 9;
    try { RegExp.prototype.test.call(1, 'a'); return 10; } catch (e) { if (!(e instanceof TypeError)) return 11; }
    try { RegExp.prototype[Symbol.match].call({}, 'a'); return 12; } catch (e) { if (!(e instanceof TypeError)) return 13; }

    try { 'abc'.includes(/b/); return 14; } catch (e) { if (!(e instanceof TypeError)) return 15; }
    try { 'abc'.startsWith(/a/); return 16; } catch (e) { if (!(e instanceof TypeError)) return 17; }
    const plain = /b/;
    plain[Symbol.match] = false;
    if (!'a/b/c'.includes(plain)) return 18;
    try { 'a'.replaceAll(/a/, 'b'); return 19; } catch (e) { if (!(e instanceof TypeError)) return 20; }
    const literal = /./g;
    Object.defineProperty(literal, Symbol.replace, {value: undefined});
    if ('aa /./g aa'.replaceAll(literal, 'z') !== 'aa z aa') return 21;

    if ('2024-05'.replace(/(\d+)-(\d+)/, '$2/$1') !== '05/2024' || 'abc'.replace(/x/, 'y') !== 'abc') return 22;
    if ('a-b-c'.replace(/-/g, '+') !== 'a+b+c' || 'a-b-c'.replaceAll(/-/g, '$$') !== 'a$b$c') return 23;
    if ('xay'.replace(/a/, "[$`|$&|$']") !== 'x[x|a|y]y' || 'ab'.replace(/(a)/, '$2$1$01$10') !== '$2aaa0b') return 24;
    if ('on 2024-05'.replace(/(?<y>\d+)-(?<m>\d+)/, '$<m>.$<y>$<none>') !== 'on 05.2024') return 25;
    if ('ab'.replace(/(a)/, '$<y>') !== '$<y>b' || 'abc'.replace(/(?:)/g, '-') !== '-a-b-c-') return 26;
    if ('\u{1F34F}'.replace(/(?:)/gu, '.') !== '.\u{1F34F}.' || 'aaa'.replace(/a/y, 'b') !== 'baa') return 27;
    const tally = /o/g;
    tally.lastIndex = 2;
    if ('foo'.replace(tally, '0') !== 'f00' || tally.lastIndex !== 0) return 28;
    const once = /o/y;
    if ('oo'.replace(once, '0') !== '0o' || once.lastIndex !== 1) return 29;
    if (RegExp.prototype[Symbol.replace].call(/(b)/, 'abc', '[$1]') !== 'a[b]c') return 30;
    try { String.prototype.replace.call(null, /a/, 'b'); return 31; } catch (e) { if (!(e instanceof TypeError)) return 32; }

    if (!same('a1b22c'.split(/\d+/), ['a', 'b', 'c']) || !same('a1b2c'.split(/(\d)/), ['a', '1', 'b', '2', 'c'])) return 33;
    if (!same('abc'.split(/(?:)/), ['a', 'b', 'c']) || !same(''.split(/x/), ['']) || !same(''.split(/(?:)/), [])) return 34;
    if (!same('a,b,c'.split(/,/, 2), ['a', 'b']) || !same('a,b'.split(/,/, 0), []) || !same('a1b'.split(/(\d)/, 2), ['a', '1'])) return 35;
    if (!same('\u{1F34F}\u{1F34F}'.split(/(?:)/u), ['\u{1F34F}', '\u{1F34F}']) || '\u{1F34F}'.split(/(?:)/).length !== 2) return 36;
    if (!same('aXbxc'.split(/x/i), ['a', 'b', 'c']) || !same('ab'.split(/(x)?b/), ['a', undefined, ''])) return 37;
    const keep = /,/g;
    keep.lastIndex = 3;
    if (!same('a,b'.split(keep), ['a', 'b']) || keep.lastIndex !== 3) return 38;
    if (!same(RegExp.prototype[Symbol.split].call(/-/, 'x-y'), ['x', 'y'])) return 39;
    const owned = /,/;
    owned.constructor = undefined;
    if (!same('a,b'.split(owned), ['a', 'b'])) return 40;
    owned.constructor = 1;
    try { 'a,b'.split(owned); return 41; } catch (e) { if (!(e instanceof TypeError)) return 42; }
    try { String.prototype.split.call(undefined, /a/); return 43; } catch (e) { if (!(e instanceof TypeError)) return 44; }
    return 0;
}
