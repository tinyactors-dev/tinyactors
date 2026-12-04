// Regenerates tests/regexp-vectors.txt, the regular expression engine's fixed vectors
// (tests/regexp-engine.c), from V8: node tools/regexp-vectors.mjs > tests/regexp-vectors.txt
// Run it with node 22. Each case is a pattern, flags, an input and a start index; V8's exec
// with the d flag gives the expected captures. Fuzzed cases come from a seeded generator.
// The cases where V8 and ES2025 differ are written by hand below, with the ES answer.

const handwritten = 
[["abc", "", "xxabcxx"], ["a|b", "", "cb"], ["(a)(b)?", "", "ac"], ["(a*)+", "", "b"], ["(a*)*", "", "b"], ["(a|ab)(c|bcd)(d*)", "", "abcd"], ["^abc$", "", "abc"], ["^b", "m", "a\nb"], ["a$", "m", "a\nb"], ["x$", "", "x\n"], ["\\bfoo\\b", "", "a foo b"], ["\\Bo", "", "foo"], ["a.c", "", "a\nc"], ["a.c", "s", "a\nc"], ["[a-z]+", "", "123abc456"], ["[^a-z]+", "", "abc123"], ["\\d+\\s\\w+", "", "x 12 ab"], ["(?<year>\\d{4})-(?<m>\\d\\d)", "", "on 2024-05"], ["(a)\\1", "", "aa"], ["(?<x>a)\\k<x>", "", "aa"], ["\\1(a)", "", "aa"], ["(a)|\\1b", "", "b"], ["a{2,3}", "", "aaaa"], ["a{2,3}?", "", "aaaa"], ["a{2,}", "", "aaaaa"], ["(?=a)a", "", "ba"], ["(?!a)\\w", "", "ab"], ["(?<=a)b", "", "ab cb"], ["(?<!a)b", "", "ab cb"], ["(?<=(\\d+)(\\d+))$", "", "1053"], ["(?<=\\1(a))b", "", "aab"], ["(?=(a+))a*b\\1", "", "baaabac"], ["(?=(a+))", "", "baaabac"], ["(.*?)a(?!(a+)b\\2c)\\2(.*)", "", "baaabaac"], ["ABC", "i", "xabcx"], ["[a-z]+", "i", "XYZ"], ["\\u017F", "i", "s"], ["\\u017F", "iu", "s"], ["\\u212A", "i", "k"], ["\\u212A", "iu", "k"], ["\u00df", "i", "SS"], ["[^x]", "", "\ud83d\ude00"], ["[^x]", "u", "\ud83d\ude00"], ["^.$", "u", "\ud83d\ude00"], ["^.$", "", "\ud83d\ude00"], ["\\u{1F600}", "u", "a\ud83d\ude00"], ["[\\u{1F600}-\\u{1F64F}]", "u", "\ud83d\ude03"], ["a+", "y", "baa", 1], ["a+", "y", "baa", 0], ["a", "g", "bba", 1], ["a", "g", "bba", 3], ["(?:a|b)*c", "", "ababababc"], ["(a?)*?b", "", "aab"], ["(?:(a)|b)+", "", "ab"], ["(?:(a)|(b))+", "", "ab"], ["(z)((a+)?(b+)?(c))*", "", "zaacbbbcac"], ["[\\b]", "", "a\bb"], ["\\cJ", "", "\n"], ["\\c1", "", "\\c1"], ["\\0", "", "a\u0000"], ["\\101", "", "A"], ["[\\101-\\102]", "", "B"], ["\\x41", "", "A"], ["\\u0041", "", "A"], ["a{", "", "a{"], ["a{1", "", "a{1"], ["]", "", "]"], ["{", "u", "{"], ["\\-", "u", "-"], ["(?:)", "", "x"], ["", "", "x"], ["a**", "", "a"], ["(?<a>x)(?<a>y)", "", "xy"], ["(?<a>x)|(?<a>y)", "", "y"], ["\\k<a>(?<a>x)", "", "x"], ["\\k", "", "k"], ["\\k", "u", "k"], ["(?i:a)b", "", "Ab"], ["(?i:a)b", "", "AB"], ["(?-i:a)b", "i", "aB"], ["(?-i:a)b", "i", "AB"], ["[\\w--\\d]+", "v", "12ab3"], ["[\\w&&[a-c]]+", "v", "xabcd"], ["[[a-z]--[aeiou]]+", "v", "abcde"], ["[\\q{x}a]", "v", "x"], ["[^\\d]", "v", "1a"], ["\\w+", "iu", "\u017fk"], ["\\W", "iu", "\u017f"], ["[^\\W]", "iu", "\u212a"], ["(?:a|())*", "", "aa"], ["(a|)*b", "", "aab"], ["(?:x*)*y", "", "xxy"], ["(?:()|a)*b", "", "ab"], ["\\b\u00e9", "u", "\u00e9"], ["\\b", "", "\u00e9"], ["[\\s\\S]+", "", "ab\nc"], ["\\S\\D\\W", "", "x1!"], ["[\\d-z]+", "", "1-z"], ["[a-\\d]", "u", "x"], ["(?<\ud835\udc53>a)", "u", "a"], ["(?<\\u{1d453}>a)", "", "a"], ["(?<a\\uD835\\uDC53>b)", "", "b"], ["a(?=b(?=c))", "", "abc"], ["(?<=a(?<!b)c)d", "", "acd"], ["(?<=\\b)a", "", "a"], ["(?<=^|,)\\w", "", "a,b"], ["(?<=(a|ab))c", "", "abc"], ["(?<=a(b)*)c", "", "abbc"], ["(?<=(?:a|bb){2})c", "", "abbc"], ["x{0}y", "", "y"], ["(a){0}\\1", "", "x"], ["a{3}", "", "aaaa"], ["(?:ab){2,}?c", "", "ababababc"], ["(\\w)\\1+", "i", "aAaB"], ["(a)\\1", "i", "aA"], ["\\u{61}", "", "u{61}"], ["\\u{2}", "", "uu"], ["[\\u{61}-\\u{63}]", "u", "b"], ["^[^\\n]*$", "m", "ab\ncd"], ["$", "", "ab"], ["^", "gm", "ab\ncd", 1], ["\\p{L}", "u", "a"], ["(a)|b", "g", "b"], ["(?:(a)|b)*", "", "aba"], ["(a)*", "", "aa"], ["((a)|b)+", "", "ab"], ["(?:a(b)?)+", "", "aba"], ["(\\2two|(one))+", "", "onetwo"], ["(?:(?=(a))a)*", "", "aa"], ["(?!(a))b", "", "b"], ["(?=(a))?a", "", "a"], ["(?:(?:a)*)*b", "", "aab"], ["(a*?)*", "", "aa"], ["(?:a?)+?b", "", "aab"], ["(a{0,2})*b", "", "aaab"], ["\\udf06", "u", "\ud834\udf06"], ["\\udf06", "", "\ud834\udf06"], ["^[\\ud834\\udf06]$", "u", "\ud834\udf06"], ["^[\\ud834\\udf06]$", "", "\ud834\udf06"], ["\\ud834\\udf06", "u", "\ud834\udf06"], ["\\ud834", "u", "\ud834\udf06"], [".", "gu", "\ud834\udf06", 1], [".", "g", "\ud834\udf06", 1], ["(?<=\\ud834)\\udf06", "", "\ud834\udf06"], ["(?<=.)b", "u", "\ud834\udf06b"], ["(?<=^.)b", "u", "\ud834\udf06b"], ["[\\u{10000}-\\u{10FFFF}]", "u", "a\ud800\udc00"], ["\\S", "u", "\ud800\udc00"], ["[^a]", "u", "\udc00"], ["\u03a3", "iu", "\u03c2"], ["\u03c3", "i", "\u03c2"], ["\\u0390", "iu", "\u1fd3"], ["\\u1fd3", "i", "\u0390"], ["\u01c5", "iu", "\u01c6"], ["\u01c5", "i", "\u01c4"], ["[\u00e0-\u00fe]", "i", "\u00c0"], ["[\u00c0-\u00de]", "i", "\u00e0"], ["[^a]", "i", "A"], ["[^\\u0000-\\u0060]", "i", "A"], ["\\w", "i", "\u017f"], ["[a-z]", "i", "\u212a"], ["[a-z]", "iu", "\u212a"], ["(a)(?:\\1)", "i", "aA"], ["(\\u0130)\\1", "i", "\u0130i"], ["(\\u0131)\\1", "iu", "\u0131I"], ["(?<a>.)(?<b>.)\\k<b>\\k<a>", "", "abba"], ["\\8", "", "8"], ["\\8", "u", "8"], ["(.)\\10", "", "aa\b0"], ["(.)(.)(.)(.)(.)(.)(.)(.)(.)(.)\\10", "", "abcdefghijj"], ["[\\d-]", "", "-"], ["[-\\d]", "u", "-"], ["[\\w-a]", "", "-"], ["\\c", "", "\\c"], ["[\\c]", "", "c"], ["[\\c_]", "", "\u001f"], ["[\\c1]", "", "\u0011"], ["^\\$", "", "$"], ["a|", "", "b"], ["|a", "", "a"], ["(?:)*", "", "a"], ["a{,5}", "", "a{,5}"], ["x{2,1}", "", "x"], ["x{99999999999}", "", "x"], ["(?=a){2}", "", "a"], ["(?<=a){2}", "", "a"], ["(?=a)*", "", "a"], ["\\b*", "", "a"], ["[]", "", "a"], ["[^]", "", "\n"], ["a[]b", "", "ab"], ["(?:a|[])", "", "a"], ["\\s+", "", "\u00a0\ufeff\u2028\u3000x"], ["\\s", "", "\u180e"], ["[\\s]", "u", "\u2029"], ["^a$", "", "a\u2028"], ["^a$", "m", "b\u2028a\u2029"], [".", "", "\u2028"], [".", "", "\r"], ["(?<a>a)(?<b>b)?", "d", "a"], ["\\B", "", "a"], ["\\B", "", ""], ["^$", "", ""], ["a|b|c|d|e", "", "e"], ["((((((((((a))))))))))\\10", "", "aa"], ["(a)|(b)|(c)\\3", "", "cc"], ["[\\uD83D\\uDE00-\\uD83D\\uDE4F]", "u", "\ud83d\ude03"], ["[\\uD83D-\\uDE4F]", "", "\ud83d"], ["\\u{", "", "u{"], ["(?<a>.)\\k<a", "u", "aa"], ["(?<a>.)\\k<a", "", "aa"]];

// Where V8 (node 22) and ES2025 differ, with the ES answer.
const differences = [
  ['# Under u or v the input is code points (22.2.7.2): V8 also matches inside a surrogate pair.'],
  ['\\B', 'su', 'A😀S', 0, 'null'],
  ['\\B', 'v', 'K😀😀É', 0, '3,3'],
  ['(?<=a)', 'u', 'a😀', 0, '1,1'],
  ['# Modifiers (ES2025, 22.2.1): node 22 reports a SyntaxError.'],
  ['(?i:a)b', '', 'Ab', 0, '0,2'],
  ['(?i:a)b', '', 'AB', 0, 'null'],
  ['(?-i:a)b', 'i', 'aB', 0, '0,2'],
  ['(?-i:a)b', 'i', 'AB', 0, 'null'],
  ['(?m:^b)', '', 'a\nb', 0, '2,3'],
  ['(?s:.)', '', '\n', 0, '0,1'],
  ['(?i-i:a)', '', 'a', 0, 'SyntaxError'],
  ['(?ii:a)', '', 'a', 0, 'SyntaxError'],
  ['# Duplicate named groups in different alternatives (ES2025): node 22 reports a SyntaxError.'],
  ['(?<a>x)|(?<a>y)', '', 'y', 0, '0,1 - 0,1'],
  ['(?:(?<a>x)|(?<a>y))\\k<a>', '', 'yy', 0, '0,2 - 0,1'],
  ['(?<a>x)(?<a>y)', '', 'xy', 0, 'SyntaxError'],
];
// Not yet here, waiting for the Unicode tables: property escapes, and the pairs only CaseFolding.txt
// relates (U+0390 and U+1FD3, U+0131 and I under iu).
const pending = new Set(['\\p{L}\tu', '\\u0390\tiu', '(\\u0131)\\1\tiu']);

let seed = 20261204;
const random = n => { seed = (seed + 0x6D2B79F5) | 0; let t = Math.imul(seed ^ (seed >>> 15), 1 | seed); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) % n; };
const pick = list => list[random(list.length)];
let groups = 0;
function atom(depth) {
  switch (random(depth > 3 ? 6 : 14)) {
    case 0: case 1: return pick(['a', 'b', 'A', 'c', '.', '\\d', '\\w', '\\s', '\\W', 'ſ', 'K', 'K', '😀', 'é']);
    case 2: return pick(['[ab]', '[^a]', '[a-c]', '[^\\w]', '[\\s\\d]', '[A-Z]', '[\\ud83d\\ude00-\\ud83d\\ude4f]']);
    case 3: return pick(['^', '$', '\\b', '\\B']);
    case 4: return groups > 0 ? '\\' + (1 + random(groups)) : 'a';
    case 5: return 'b';
    case 6: case 7: groups++; return '(' + alternatives(depth + 1) + ')';
    case 8: return '(?:' + alternatives(depth + 1) + ')';
    case 9: return '(?=' + alternatives(depth + 1) + ')';
    case 10: return '(?!' + alternatives(depth + 1) + ')';
    case 11: return '(?<=' + alternatives(depth + 1) + ')';
    case 12: return '(?<!' + alternatives(depth + 1) + ')';
    default: groups++; return `(?<n${groups}>` + alternatives(depth + 1) + ')';
  }
}
function term(depth) {
  const text = atom(depth);
  if (/^(\^|\$|\\b|\\B|\(\?<[=!])/.test(text)) return text;
  return random(10) < 5 ? text + pick(['*', '+', '?', '{2}', '{1,3}', '{0,2}', '*?', '+?', '??', '{2,}?']) : text;
}
function alternatives(depth) {
  let text = '';
  for (let count = 1 + random(3); count; --count) text += term(depth);
  if (depth < 4 && random(4) === 0) text += '|' + alternatives(depth + 1);
  return text;
}
const fuzzed = [];
while (fuzzed.length < 400) {
  groups = 0;
  const pattern = alternatives(0);
  const flags = pick(['', 'i', 'm', 's', 'u', 'iu', 'mi', 'su', 'g', 'y', 'v', 'iv']);
  let input = '';
  for (let count = random(9); count; --count)
    input += pick(['a', 'b', 'A', 'B', ' ', '\n', 'c', 'ſ', 'k', 'K', 's', 'S', '1', '😀', '\ud83d', 'é', 'É']);
  fuzzed.push([pattern, flags, input, /[gy]/.test(flags) ? random(input.length + 1) : 0]);
}

const inside = (text, index) => index > 0 && index < text.length &&
  /[\udc00-\udfff]/.test(text[index]) && /[\ud800-\udbff]/.test(text[index - 1]);
function expected([pattern, flags, input, start = 0]) {
  let match;
  try {
    const expression = new RegExp(pattern, flags.includes('d') ? flags : flags + 'd');
    if (!/[gy]/.test(flags) && start) return undefined;
    expression.lastIndex = start;
    match = expression.exec(input);
  } catch { return 'SyntaxError'; }
  if (!match) return 'null';
  if (/[uv]/.test(flags) && match.indices.some(pair => pair && (inside(input, pair[0]) || inside(input, pair[1])))) return undefined;
  return match.indices.map(pair => pair ? pair.join(',') : '-').join(' ');
}
// Printable ASCII but %, \t and space stays; any other unit is %XXXX.
const field = text => Array.from({ length: text.length }, (_, index) => {
  const unit = text.charCodeAt(index);
  return unit > 0x20 && unit < 0x7f && unit !== 0x25 ? text[index] : '%' + unit.toString(16).toUpperCase().padStart(4, '0');
}).join('');
const lines = ['# The regular expression engine\'s vectors (tests/regexp-engine.c), from tools/regexp-vectors.mjs.',
  '# pattern, flags, input, start, expected: captures as start,end (- unset), null or SyntaxError.',
  '# Fields are tab-separated; %XXXX is a UTF-16 unit. An empty field is %.'];
const write = ([pattern, flags, input, start = 0], answer) =>
  lines.push([pattern, flags, input].map(text => text === '' ? '%' : field(text)).concat(String(start), answer).join('\t'));
lines.push('# Written by hand; V8 answers.');
const listed = new Set(differences.filter(item => item.length > 1).map(item => item.slice(0, 3).join('\t')));
for (const item of handwritten) { if (listed.has(item.slice(0, 3).join('\t')) || pending.has(item.slice(0, 2).join('\t'))) continue; const answer = expected(item); if (answer !== undefined) write(item, answer); }
lines.push('# Fuzzed; V8 answers.');
for (const item of fuzzed) { const answer = expected(item); if (answer !== undefined) write(item, answer); }
for (const item of differences) item.length === 1 ? lines.push(item[0]) : write(item, item[4]);
process.stdout.write(lines.join('\n') + '\n');
