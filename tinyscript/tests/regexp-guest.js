// RegExp's @@match and @@replace in guest code: a guest exec, a getter of exec and a replacement function.
export function main() {
    const visits = [];
    const words = /w/g;
    words.exec = function (text) {
        visits.push(words.lastIndex);
        return visits.length < 3 ? {0: 'w' + visits.length} : null;
    };
    const found = words[Symbol.match]('ignored');
    if (found.length !== 2 || found[0] !== 'w1' || found[1] !== 'w2' || visits.join() !== '0,0,0') return 1;
    let reads = 0;
    const counted = /b/g;
    Object.defineProperty(counted, 'exec', {get() { reads++; return undefined; }});
    if (counted[Symbol.match]('abcb').join() !== 'b,b' || reads !== 3) return 2;
    if (/b/g[Symbol.replace]('abcb', (m, at, text) => `<${m}${at}${text.length}>`) !== 'a<b14>c<b34>') return 3;
    if ('2024-05'.replace(/(?<y>\d+)-(\d+)/, (m, y, mo, at, text, groups) => `${groups.y}/${mo}@${at}`) !== '2024/05@0') return 4;
    const shaped = /./;
    shaped.exec = () => ({length: 3, 0: 'bc', 1: 'x', 2: undefined, index: 1, groups: {n: 'N'}});
    if (shaped[Symbol.replace]('abcd', '[$1|$2|$<n>|$&|$`|$\'|$$|$3]') !== 'a[x||N|bc|a|d|$|$3]d') return 5;
    const nullGroups = /./;
    nullGroups.exec = () => ({length: 1, 0: '', index: 0, groups: null});
    try { nullGroups[Symbol.replace]('bar', ''); return 6; } catch (e) { if (!(e instanceof TypeError)) return 7; }
    const bad = /./;
    bad.exec = () => 1;
    try { bad[Symbol.match]('a'); return 8; } catch (e) { if (!(e instanceof TypeError)) return 9; }
    const fixed = /b/g;
    Object.defineProperty(fixed, 'exec', {get() { Object.defineProperty(fixed, 'lastIndex', {writable: false}); }});
    try { fixed[Symbol.match]('abc'); return 10; } catch (e) { if (!(e instanceof TypeError)) return 11; }
    if ('aXbX'.replace(/X/g, () => '-') !== 'a-b-') return 12;
    // matchAll's matcher is the species' instance, so a subclass's exec runs at each step of a for-of,
    // a spread and Array.from, an empty match advancing by a code point under u.
    const steps = [];
    class Logged extends RegExp { exec(text) { steps.push(this.lastIndex); return super.exec(text); } }
    const at = [];
    for (const m of 'a\u{1F600}b'.matchAll(new Logged('', 'gu'))) at.push(m.index);
    if (at.join() !== '0,1,3,4' || steps.join() !== '0,1,3,4,5') return 13;
    if ([...'xaxa'.matchAll(new Logged('a', 'g'))].map(m => m.index).join() !== '1,3') return 14;
    if (Array.from('abab'.matchAll(new Logged('b', 'g'))).map(m => m.index).join() !== '1,3') return 15;
    class Failing extends RegExp { exec() { throw new RangeError('exec'); } }
    try { for (const m of 'a'.matchAll(new Failing('a', 'g'))) return 16; return 17; } catch (e) { if (!(e instanceof RangeError)) return 18; }
    // match and replace keep a plain RegExp in C; an object lastIndex or a program's flags getter is guest code.
    const guestReads = [];
    const lastIndexed = /b/;
    lastIndexed.lastIndex = {valueOf() { guestReads.push('lastIndex'); return 0; }};
    if ('abc'.match(lastIndexed)[0] !== 'b' || guestReads.join() !== 'lastIndex') return 19;
    const flagsBefore = Object.getOwnPropertyDescriptor(RegExp.prototype, 'flags');
    Object.defineProperty(RegExp.prototype, 'flags', {get() { guestReads.push('flags'); return ''; }, configurable: true});
    const replacedText = 'aa'.replace(/a/g, 'b'), matchedList = 'aa'.match(/a/g);
    Object.defineProperty(RegExp.prototype, 'flags', flagsBefore);
    if (replacedText !== 'ba' || matchedList[0] !== 'a' || matchedList.length !== 1 || guestReads.join() !== 'lastIndex,flags,flags') return 20;
    if ('x-y'.replace(/-/g, '+') !== 'x+y' || 'a1b22'.match(/\d+/g).join() !== '1,22') return 21;
    return 0;
}
