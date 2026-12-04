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
    return 0;
}
