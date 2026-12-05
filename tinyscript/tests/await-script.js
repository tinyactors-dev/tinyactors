// await is an identifier in a classic script outside async code (run with --script).
var await = 3;
function plus(await) { return 1 + await; }
await = plus(await);
console.log(await);
