function make(pattern, flags) { return new RegExp(pattern, flags); }

export function main() {
    const digits = new RegExp('\\d+', 'g');
    if (digits.source !== '\\d+' || digits.flags !== 'g' || !digits.global || digits.lastIndex !== 0) return 1;
    if (Object.getPrototypeOf(digits) !== RegExp.prototype || RegExp.prototype.constructor !== RegExp) return 2;
    if ('a12b345'.match(digits).join() !== '12,345' || RegExp.length !== 2) return 3;
    if (new RegExp('').source !== '(?:)' || new RegExp().source !== '(?:)' || new RegExp(undefined, undefined).flags !== '') return 4;
    if (new RegExp('a/b').source !== 'a\\/b' || new RegExp('[/]').source !== '[/]' || new RegExp('\n').source !== '\\n') return 5;
    if (!new RegExp('a/b').test('xa/b') || !new RegExp('\\\n').test('\n') || new RegExp(' ').source !== '\\u2028') return 6;
    const literal = /ab+c/i;
    if (RegExp(literal) !== literal || new RegExp(literal) === literal) return 7;
    const copy = new RegExp(literal, 'g');
    if (copy.source !== 'ab+c' || copy.flags !== 'g' || !copy.test('xABBC') === false || copy.test('ABC')) return 8;
    const again = new RegExp(copy);
    if (again.flags !== 'g' || again.source !== 'ab+c' || again === copy) return 9;
    const like = { [Symbol.match]: true, source: 'x.y', flags: 'y', constructor: RegExp };
    if (RegExp(like) !== like) return 10;
    const built = new RegExp(like);
    if (built.source !== 'x.y' || !built.sticky || !built.test('xzy')) return 11;
    if (String(new RegExp(42, 'm')) !== '/42/m' || String(make(true)) !== '/true/') return 12;
    for (const [text, letters] of [['(', ''], ['a', 'gg'], ['a', 'uv'], ['a', 'z'], ['\\c', 'u'], ['a{2,1}', '']]) {
        try { new RegExp(text, letters); return 13; } catch (e) { if (e.name !== 'SyntaxError') return 14; }
    }
    try { new RegExp(Symbol()); return 15; } catch (e) { if (e.name !== 'TypeError') return 16; }
    if (!make('o', 'g').global || new RegExp(null).source !== 'null') return 17;
    const first = make('shared+', 'i'), second = make('shared+', 'i'), third = make('shared+', 'g');
    if (first === second || !second.test('SHAREDD') || third.test('SHARED') || !third.test('shared')) return 18;
    for (let index = 0; index < 40; ++index)
        if (!make('k' + index + '$', index % 2 ? 'i' : '').test('xk' + index)) return 19;
    if (!first.test('Shared') || first.flags !== 'i') return 20;
    if (RegExp[Symbol.species] !== RegExp) return 21;
    class Tagged extends RegExp { tag() { return 'tagged:' + this.source; } }
    const tagged = new Tagged('t+', 'y');
    if (!(tagged instanceof Tagged) || tagged.tag() !== 'tagged:t+' || !tagged.sticky || !tagged.test('tt')) return 22;
    const changed = /old/g;
    changed.lastIndex = 3;
    if (changed.compile('new', 'i') !== changed || changed.source !== 'new' || changed.flags !== 'i' || changed.lastIndex !== 0) return 23;
    if (!changed.test('NEW') || changed.compile(/z/m).flags !== 'm' || changed.source !== 'z') return 24;
    try { changed.compile(/z/, 'g'); return 25; } catch (e) { if (e.name !== 'TypeError') return 26; }
    if ('a-b-c'.split(new RegExp('-')).join() !== 'a,b,c' || 'abc'.replace(new RegExp('b', 'g'), 'X') !== 'aXc') return 27;
    if ([...'a1b2'.matchAll(new RegExp('\\d', 'g'))].length !== 2) return 28;
    const relaxed = /x/;
    Object.defineProperty(relaxed, 'flags', { value: 'i' });
    if ('aXbxc'.split(relaxed).join() !== 'a,b,c' || /x/.flags !== '') return 29;
    const every = /q/g;
    Object.defineProperty(every, 'flags', { value: 'gi' });
    if ([...'qQq'.matchAll(every)].length !== 3) return 30;
    const needle = ['b', 'c+'][1];
    const search = String.prototype.search;
    if (search.call('abccc', needle) !== 2 || search.call('abc', needle + 'z') !== -1 || search.call('a(', '\\(') !== 1) return 31;
    const match = String.prototype.match, matchAll = String.prototype.matchAll;
    if (match.call('a1b22', '\\d+')[0] !== '1' || match.call('ab', 'x') !== null) return 32;
    if ([...matchAll.call('a1b22', '\\d+')].map(found => found[0]).join() !== '1,22') return 33;
    return 0;
}
