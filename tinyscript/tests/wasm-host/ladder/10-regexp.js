// Searches and tests of order references in the module's own code: a literal pattern, one built at
// run time from strings (its descriptor sets bit 31), and a RegExp whose exec is replaced. The
// search protocol runs in the module; each match runs in the runtime.
const references = ['ord-1042-eu', 'ORD-77-us', 'refund-9', 'ord-5-apac'];

export function main() {
    const region = ['-', '(eu|us)', '$'];
    const dynamic = region[0] + region[1] + region[2];
    const traced = /ord/i;
    let calls = 0;
    traced.exec = function (text) { calls++; return text.startsWith('ORD') ? { index: 0 } : null; };
    return {
        literal: references.map((reference) => reference.search(/\d+/)),
        tested: references.filter((reference) => /^ord-\d+/.test(reference)).length,
        dynamic: references.map((reference) => reference.search(dynamic)),
        direct: references[0].search(/-eu$/) + references[1].search(dynamic),
        traced: references[1].search(traced) + references[2].search(traced),
        calls,
    };
}
