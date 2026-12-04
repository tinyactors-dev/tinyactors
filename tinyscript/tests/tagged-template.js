// Tagged templates: one frozen template object per site, its raw strings, and the tag's receiver.
function parts(strings, first, second) {
    const raw = strings.raw;
    return strings[0] + '|' + strings[1] + '|' + strings[2] + '#' + raw[0] + '|' + raw[1] + '|' + raw[2] + '#' + first + ',' + second;
}
function site(strings) { return strings; }
function sites() {
    const seen = [];
    for (let i = 0; i < 2; ++i) seen.push(site`a${i}b`);
    return seen;
}
const order = { name: 'order', total(strings, amount) { return this.name + strings[0] + amount + strings[1]; } };
function Receipt(text) { this.text = text; }
function receipt(strings) { return Receipt; }

export function main() {
    if (parts`x${1}y\n${2}z` !== 'x|y\n|z#x|y\\n|z#1,2') return 1;
    const both = sites(), first = both[0], second = both[1];
    if (first !== second || site`a${0}b` === first) return 2;
    if (!Object.isFrozen(first) || !Object.isFrozen(first.raw) || first.length !== 2) return 3;
    const raw = Object.getOwnPropertyDescriptor(first, 'raw');
    if (raw.enumerable || raw.writable || raw.configurable) return 4;
    if (order.total`total ${12} EUR` !== 'ordertotal 12 EUR') return 5;
    const invalid = site`\unicode`;
    if (invalid[0] !== undefined || invalid.raw[0] !== '\\unicode') return 6;
    if (site``.length !== 1 || site``[0] !== '' || site`${1}${2}`.length !== 3) return 7;
    if (!(new receipt`paid` instanceof Receipt)) return 8;
    if (String.raw`a\t${1}b` !== 'a\\t1b') return 9;
    return 0;
}
