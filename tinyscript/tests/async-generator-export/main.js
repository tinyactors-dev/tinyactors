// An async generator a module exports is a value its importers take: a default export, a named one, through a namespace.
import make from "./lib.js";
import * as ns from "./lib.js";
export async function main() {
    const out = [];
    for await (const v of make(3)) out.push(v);
    const it = ns.named("a", "b");
    out.push(JSON.stringify(await it.next()), JSON.stringify(await it.return("x")), JSON.stringify(await it.next()));
    out.push(Object.prototype.toString.call(it), ns.named.name, ns.default.name, typeof ns.named.prototype);
    return out.join(" ");
}
