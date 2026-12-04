export function main() {
    const composed = 'é', decomposed = 'é';
    if (decomposed.normalize() !== composed || decomposed.normalize('NFC') !== composed) return 1;
    if (composed.normalize('NFD') !== decomposed || 'abc'.normalize('NFD') !== 'abc') return 2;
    if ('ﬁ'.normalize('NFKC') !== 'fi' || 'ﬁ'.normalize('NFC') !== 'ﬁ') return 3;
    if ('ẛ̣'.normalize('NFD') !== 'ẛ̣' || 'ẛ̣'.normalize('NFKC') !== 'ṩ') return 4;
    if ('ẛ̣'.normalize('NFC') !== 'ẛ̣' || 'ẛ̣'.normalize('NFKD') !== 'ṩ') return 5;
    if ('가'.normalize('NFD') !== '가' || '각'.normalize() !== '각') return 6;
    if ('ą́'.normalize('NFD') !== 'ą́' || 'ą́'.normalize('NFD') !== 'ą́') return 7;
    if ('क़'.normalize() !== 'क़' || 'Ω'.normalize() !== 'Ω') return 8;
    if ('𝅗𝅥'.normalize() !== '𝅗𝅥' || '\ud800x'.normalize('NFD') !== '\ud800x') return 9;
    let error = null;
    try { 'a'.normalize('nfc'); } catch (caught) { error = caught; }
    if (!(error instanceof RangeError)) return 10;
    if (String.prototype.normalize.length !== 0 || String.prototype.localeCompare.length !== 1) return 11;
    if (composed.localeCompare(decomposed) !== 0 || 'a'.localeCompare('b') !== -1 || 'b'.localeCompare('a') !== 1) return 12;
    if ('a'.localeCompare('ab') !== -1 || ''.localeCompare('') !== 0 || 'undefined'.localeCompare() !== 0) return 13;
    return 0;
}
