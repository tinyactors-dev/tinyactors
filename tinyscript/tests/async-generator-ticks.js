// An async generator's request settles as its body completes: a bare or implicit return at once, a
// return with a value after awaiting it (15.6.2, 27.6.3.5), in the order V8 gives.
const log = [];
async function* drained() {}
async function* closed() { return; }
async function* refunded() { return "refund"; }
async function* settled() { return Promise.resolve("settled"); }
Promise.resolve().then(() => log.push("tick 1")).then(() => log.push("tick 2")).then(() => log.push("tick 3"))
  .then(() => console.log(log.join(",")));
drained().next().then((r) => log.push(`drained ${r.done}`));
closed().next().then((r) => log.push(`closed ${r.done}`));
refunded().next().then((r) => log.push(`refunded ${r.value}`));
settled().next().then((r) => log.push(`settled ${r.value}`));
