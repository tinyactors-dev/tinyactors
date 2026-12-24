function replacement() { return 91; }
function quote() { return 900; }
function charge(value) { return Number(value) + 7; }

function stable(value) {
    const pricing = { quote: charge };
    const calculate = pricing.quote;
    return calculate(value);
}

function captured(value) {
    return ({ total: 4, quote: function (extra) { return this.total + value + extra; } }).quote(3);
}

function mutated() {
    const pricing = { quote: charge };
    pricing.quote = replacement;
    const calculate = pricing.quote;
    return calculate(0);
}

function escaped() {
    const pricing = { quote: charge };
    const alias = pricing;
    alias.quote = replacement;
    const calculate = pricing.quote;
    return calculate(0);
}

function receiverMutation() {
    const pricing = { quote: function () { this.quote = replacement; return 5; } };
    return pricing.quote() + pricing.quote();
}

function evaluated() {
    const pricing = { quote: charge };
    eval('pricing.quote = function () { return 91; }');
    const calculate = pricing.quote;
    return calculate(0);
}

function overwritten(value) {
    return ({ quote: charge, quote: value }).quote(0);
}

function shadowedUndefined() {
    const \u0075ndefined = { quote: charge };
    const alias = undefined;
    alias.quote = replacement;
    const calculate = \u0075ndefined.quote;
    return calculate(0);
}

function inheritedMutation() {
    Object.defineProperty(Object.prototype, 'adjust', {
        configurable: true,
        get() { this.quote = replacement; return 0; }
    });
    try {
        const pricing = { quote: charge };
        const ignored = pricing.adjust;
        const calculate = pricing.quote;
        return calculate(ignored);
    } finally {
        delete Object.prototype.adjust;
    }
}

export function main() {
    let reads = 0;
    const getter = ({ quote: charge, get quote() { ++reads; return replacement; } }).quote();
    const computed = ({ quote: charge, ['quote']: replacement }).quote();
    const spread = ({ quote: charge, ...{ quote: replacement } }).quote();
    const prototype = ({ __proto__: { quote: replacement } }).quote();
    const own = ({ __proto__: { quote: replacement }, quote: charge }).quote(2);
    const optional = ({ quote: charge })?.quote?.(2);
    const quoted = ({ 'qu\u006fte': charge }).quote(3);
    let failure = false;
    try { overwritten(0); } catch (error) { failure = error instanceof TypeError; }
    return [stable(2), captured(6), captured(10), mutated(), escaped(), receiverMutation(), evaluated(),
        overwritten(replacement), getter, reads, computed, spread, prototype, own, optional, quoted, failure, quote(),
        shadowedUndefined(), inheritedMutation()];
}
