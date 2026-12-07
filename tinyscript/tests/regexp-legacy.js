// RegExp's legacy static accessors (Annex B, the RegExp legacy features): what the last successful
// match of a RegExp made by %RegExp% leaves on the constructor.
export function main() {
    if (RegExp.lastMatch !== '' || RegExp.$1 !== '' || RegExp.input !== '') return 1;
    if (!/(\d+)-(\d+)/.test('order 12-345 shipped')) return 2;
    if (RegExp.$1 !== '12' || RegExp.$2 !== '345' || RegExp.$3 !== '' || RegExp.lastMatch !== '12-345') return 3;
    if (RegExp['$&'] !== '12-345' || RegExp.lastParen !== '345' || RegExp['$+'] !== '345') return 4;
    if (RegExp.leftContext !== 'order ' || RegExp['$`'] !== 'order ' || RegExp.rightContext !== ' shipped' || RegExp["$'"] !== ' shipped') return 5;
    if (RegExp.input !== 'order 12-345 shipped' || RegExp.$_ !== RegExp.input) return 6;
    // A failed match leaves them; a match without groups clears the groups.
    if (/x(y)/.exec('none') !== null || RegExp.$1 !== '12') return 7;
    if ('cart: 3 items'.replace(/\d/, '#') !== 'cart: # items' || RegExp.$1 !== '' || RegExp.lastMatch !== '3' || RegExp.lastParen !== '') return 8;
    // A group that did not take part is the empty string; lastParen is the last group.
    if (!/(a)|(b)/.test('b') || RegExp.$1 !== '' || RegExp.$2 !== 'b' || RegExp.lastParen !== 'b') return 9;
    if (!/(a)|(b)/.test('a') || RegExp.$1 !== 'a' || RegExp.lastParen !== '') return 10;
    // Setting input changes only input.
    RegExp.input = 42;
    if (RegExp.$_ !== '42' || RegExp.lastMatch !== 'a') return 11;
    const n = Object.getOwnPropertyDescriptor(RegExp, '$9'), input = Object.getOwnPropertyDescriptor(RegExp, 'input');
    if (n.enumerable || !n.configurable || n.set !== undefined || typeof input.set !== 'function') return 12;
    try { n.get.call(/x/); return 13; } catch (e) { if (!(e instanceof TypeError)) return 14; }
    try { input.set.call({}, 'x'); return 15; } catch (e) { if (!(e instanceof TypeError)) return 16; }
    class Ticket extends RegExp {}
    try { Ticket.lastMatch; return 17; } catch (e) { if (!(e instanceof TypeError)) return 18; }
    return 0;
}
