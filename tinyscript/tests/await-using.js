// await using in an async function's blocks and for-of heads: Symbol.asyncDispose awaited,
// Symbol.dispose's result discarded, null owing an await; a disposal's error suppressing the
// one thrown; a TypeError for a value with neither method. Prints its log.
async function run() {
    let log = "";
    const tick = () => Promise.resolve().then(() => { log += "."; });
    const sync = (n) => ({ [Symbol.dispose]() { log += "s" + n; } });
    const asyn = (n) => ({ async [Symbol.asyncDispose]() { log += "a" + n; } });
    {
        await using a = asyn(1);
        await using b = sync(2);
        using c = sync(3);
        await using d = null;
        log += "b";
    }
    log += "|";
    try {
        await using e = { async [Symbol.asyncDispose]() { throw new Error("ae"); } };
        throw new Error("body");
    } catch (err) { log += (err instanceof SuppressedError) + err.error.message + err.suppressed.message; }
    log += "|";
    for (await using x of [asyn(5), null, sync(6)]) { log += "t"; }
    log += "|";
    try { await using f = {}; } catch (err) { log += err instanceof TypeError; }
    return log;
}
run().then((v) => console.log(v), (e) => console.log("rejected", e));
