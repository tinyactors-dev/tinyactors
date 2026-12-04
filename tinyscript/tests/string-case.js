export function main() {
    if ('Hello, World'.toLowerCase() !== 'hello, world' || 'Hello, World'.toUpperCase() !== 'HELLO, WORLD') return 1;
    if ('ÀÉÎõü'.toLowerCase() !== 'àéîõü' || 'àéîõüÿ'.toUpperCase() !== 'ÀÉÎÕÜŸ') return 2;
    if ('straße'.toUpperCase() !== 'STRASSE' || 'ﬁ'.toUpperCase() !== 'FI' || 'ŉ'.toUpperCase() !== 'ʼN') return 3;
    if ('İ'.toLowerCase() !== 'i̇' || 'İ'.toLowerCase().length !== 2) return 4;
    if ('ΟΔΟΣ'.toLowerCase() !== 'οδος' || 'Σ'.toLowerCase() !== 'σ' || 'ΑΣ.'.toLowerCase() !== 'ας.') return 5;
    if ('ΑΣ́Β'.toLowerCase() !== 'ασ́β' || 'ΆΣ'.toLowerCase() !== 'άς') return 6;
    if ('𐐀𐐨'.toLowerCase() !== '𐐨𐐨' || '𐐨'.toUpperCase() !== '𐐀' || '\ud801'.toUpperCase() !== '\ud801') return 7;
    if ('ǅ'.toLowerCase() !== 'ǆ' || 'ǅ'.toUpperCase() !== 'Ǆ' || 'ā'.toUpperCase() !== 'Ā') return 8;
    if ('ΐ'.toUpperCase() !== 'Ϊ́' || 'ᾳ'.toUpperCase() !== 'ΑΙ') return 9;
    if ('Mixed'.toLocaleLowerCase('tr') !== 'mixed' || 'Mixed'.toLocaleUpperCase() !== 'MIXED') return 10;
    if (String.prototype.toUpperCase.call(true) !== 'TRUE' || String.prototype.toLowerCase.call(12) !== '12') return 11;
    let threw = false;
    try { String.prototype.toLowerCase.call(null); } catch (error) { threw = error instanceof TypeError; }
    if (!threw) return 12;
    if (String.prototype.toUpperCase.length !== 0 || String.prototype.toLocaleLowerCase.name !== 'toLocaleLowerCase') return 13;
    return 0;
}
