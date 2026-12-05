// using and await using at a module's top level: the module steps run in a scope whose resources
// are disposed of at their end, the last first, awaited for await using (a top-level await makes
// the steps an async body). main reads the log after the module has run.
let log = "";
await using a = { async [Symbol.asyncDispose]() { log += "a"; } };
await using b = null;
using c = { [Symbol.dispose]() { log += "c"; } };
await using d = { [Symbol.dispose]() { log += "d"; } };
log += "top";
export function main() { return log; }
