// A classical for's let bindings are one per iteration (CreatePerIterationEnvironment): a closure
// made in an iteration keeps that iteration's value, also across continue and in the head itself.
export function main() {
    const fs = [];
    for (let i = 0; i < 3; i++) fs.push(() => i);
    if (fs.map((f) => f()).join(",") !== "0,1,2") return 1;
    const gs = [];
    for (let i = 0, g = () => i; i < 2; i++) { gs.push(g); gs.push(() => i); }
    if (gs.map((f) => f()).join(",") !== "0,0,0,1") return 2;
    const hs = [];
    for (let i = 0; i < 4; i++) { if (i == 1) continue; hs.push(() => i * 10); }
    if (hs.map((f) => f()).join(",") !== "0,20,30") return 3;
    const ks = [];
    for (let i = 0; i < 2; i++) { ks.push(() => i); i += 0; ks.push(() => i++); }
    if (ks.map((f) => f()).join(",") !== "0,0,1,1") return 4;
    return 0;
}
