function mutate(a:unknown) { a[0]=1; return 3; }
export function main() {
    const s = '🪲abc🪲';
    if (s.at(-2) !== '\ud83e' || s.at(-8) !== undefined || s.at(7) !== undefined || s.at(-7.9) !== s.at(0)) return 1;
    if (s.codePointAt(0) !== 0x1fab2 || s.codePointAt(1) !== 0xdeb2 || s.codePointAt(-1) !== undefined) return 2;
    if (s.substring(5,2) !== 'abc' || s.slice(-5,-2) !== 'abc' || s.slice(3,1) !== '') return 3;
    if (s.indexOf('🪲',2) !== 5 || s.lastIndexOf('🪲',4) !== 0 || s.lastIndexOf('🪲',NaN) !== 5) return 4;
    if (s.includes('ac') || !s.includes('ab',2) || !s.startsWith('ab',2) || !s.endsWith('bc',5)) return 5;
    if (!''.includes('') || !''.endsWith('') || 'undefined'.indexOf() !== 0 || s.lastIndexOf('',Infinity) !== 7) return 6;
    if ('\ufeff a\n'.trim() !== 'a' || ' a '.trimEnd() !== ' a' || ' a '.trimStart() !== 'a ') return 7;
    const broken = 'a\ud800x\udc00🪲';
    if (broken.isWellFormed() || !s.isWellFormed() || broken.toWellFormed() !== 'a�x�🪲') return 8;
    const a=[0];
    if ('abc'.charAt(a,mutate(a)) !== 'b') return 9;
    if (s.substring(a,mutate(a)) !== s.slice(1,3)) return 10;
    const string='ab'+'cd';
    if (string.slice(0,2)+'x' !== 'abx' || string !== 'abcd') return 11;
    return 0;
}
