// using and await using in a for statement's head: the resources are disposed of once, in
// reverse order, when the loop ends (its test, break, return, throw), never per turn; the
// bindings are constants the body and its closures share. Returns the log of each case.
export async function main() {
    let log = "";
    const resource = (name) => ({ name, [Symbol.dispose]() { log += name; } });
    let out = "";

    // Ends by its test: disposed of after the last turn, the last declared first.
    for (using a = resource("a"), b = resource("b"), none = null; log.length < 3; ) log += "+";
    out += log + "|";

    // break, continue and an inner break; a closure sees the one binding.
    log = "";
    const seen = [];
    for (using c = resource("c"); seen.length < 4; ) {
        seen.push(() => c.name);
        if (seen.length === 1) continue;
        for (let i = 0; ; i++) if (i === 1) break;
        if (seen.length === 3) break;
    }
    out += log + seen.map((f) => f()).join("") + "|";

    // return and throw leave through the disposal.
    log = "";
    function leave(how) {
        for (using r = resource(how); ; ) {
            if (how === "r") return "returned";
            throw new Error("thrown");
        }
    }
    out += leave("r");
    try { leave("t"); } catch (e) { out += e.message; }
    out += log + "|";

    // A later initializer that throws disposes of the earlier ones; an assignment is a TypeError.
    log = "";
    try {
        for (using d = resource("d"), e = (() => { throw new Error("init"); })(); ; ) log += "body";
    } catch (e) { out += e.message + log; }
    try {
        for (using i = null; i === null; i = 1) {}
    } catch (e) { out += e instanceof TypeError; }
    out += "|";

    // await using: Symbol.asyncDispose awaited at the end.
    log = "";
    for (await using w = { async [Symbol.asyncDispose]() { log += "w"; } }, k = null; ; ) break;
    return out + log;
}
