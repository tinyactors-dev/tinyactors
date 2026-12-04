function locate(receiver, pattern) { return receiver.search(pattern); }

export function main() {
    if ('🐜aab'.search(/a+b/) !== 2 || 'zzz'.search(/a+b/) !== -1) return 1;
    if ('baa'.search(/a|aa/) !== 1 || 'baa'.search(/aa|a/) !== 1) return 2;
    if ('ba'.search(/^a/) !== -1 || 'aba'.search(/a$/) !== 2) return 3;
    if ('abc'.search(/$/) !== 3 || ''.search(/^$/) !== 0 || 'x'.search(/^$/) !== -1) return 4;
    if ('aba'.search(/b*/) !== 0 || 'abc'.search() !== 0 || ''.search('') !== 0) return 5;
    if ('/x\\'.search(/x\\$/) !== 1 || 'AB'.search(/b/i) !== 1) return 6;
    if ('x991'.search('9+') !== 1 || 'x.1'.search('\\.') !== 1) return 7;
    const parts = ['9', '+', '\\', '(', 'b|c', ')', '\\p{L}'];
    if ('x991'.search(parts[0] + parts[1]) !== 1 || 'abc'.search(parts[3] + parts[4] + parts[5]) !== 1) return 24;
    if ('x991'.search(parts[0] + parts[1]) !== 1 || 'zzz'.search(String(7)) !== -1 || 'ap{L}'.search(parts[6]) !== 1) return 25;
    if ('1\\p'.search(parts[2] + 'p') !== 2 || '+p'.search(parts[2] + parts[1]) !== 0) return 26;
    try { 'x'.search(parts[3]); return 27; } catch (e) { if (e.name !== 'SyntaxError') return 28; }
    const pattern = /a/i;
    if (pattern === /a/i || pattern.source !== 'a' || pattern.flags !== 'i') return 8;
    if (Object.hasOwn(pattern, 'source') || !Object.hasOwn(pattern, 'lastIndex') ||
        Object.getPrototypeOf(pattern) !== RegExp.prototype) return 9;
    pattern.lastIndex = 99;
    if (locate('🍏A', pattern) !== 2 || pattern.lastIndex !== 99 || !pattern.test('A')) return 10;
    const target = { tag: 18, search(p) { return this.tag + p.source.length; } };
    if (locate(target, /abcd/) !== 22) return 11;
    const custom = { [Symbol.search](v) { return this.tag + v; }, tag: 2 };
    if (locate('x', custom) !== '2x') return 12;
    pattern[Symbol.search] = function(v) { return this === pattern && v === 'x' ? 41 : -2; };
    if (locate('x', pattern) !== 41) return 13;
    const hook = /x/;
    hook.lastIndex = -1;
    hook.exec = function(v) { if (this.lastIndex !== 0 || v !== 'needle') throw 99; this.lastIndex = 5; return {index: 17}; };
    if ('needle'.search(hook) !== 17 || hook.lastIndex !== -1) return 14;
    hook.exec = function() { return null; };
    if (hook.test('x') || 'hay'.search(hook) !== -1 || hook.lastIndex !== -1) return 15;
    hook.exec = function() { return 1; };
    try { hook.test('x'); return 16; } catch (e) { if (e.name !== 'TypeError') return 17; }
    RegExp.prototype[Symbol.search] = function() { return 22; };
    if ('abc'.search('a') !== 22) return 18;
    String.prototype.search = function(value) { return value.source === 'x' ? 85 : 2; };
    if ('abc'.search(/x/) !== 85) return 19;
    try { pattern.source = 'changed'; return 20; } catch (e) { if (e.name !== 'TypeError') return 21; }
    const borrowed = Object.setPrototypeOf([], RegExp.prototype);
    try { const source = borrowed.source; return 22; } catch (e) { if (e.name !== 'TypeError') return 23; }
    return 0;
}
