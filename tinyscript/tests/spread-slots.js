// A spread's temporaries are its statement's: nested and repeated spreads in loops, arguments and literals.
const orders = [1, 2, 3], refunds = [4];
function total(...amounts) { return amounts.reduce((a, b) => a + b, 0); }
let sum = 0;
for (let i = 0; i < 3; ++i) { const all = [...orders, ...refunds, ...[...orders]]; sum += total(...all, ...refunds); }
const nested = [...[...orders].map((x) => [...refunds, x])];
console.log(sum, JSON.stringify(nested), total(...orders, ...[...refunds, ...orders]));
