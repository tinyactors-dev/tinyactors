debugger;
debugger
export function main() {
    let calls = 0;
    for (let i = 0; i < 3; i++)
        if (i === 1) debugger; else calls++;
    debugger /* ASI at the line break inside this comment
    */ calls++;
    while (false) debugger;
    if (true) { debugger }
    const names = {debugger: 1};
    return calls + names.debugger - 4;
}
debugger
