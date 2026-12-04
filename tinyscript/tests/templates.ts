export function main() {
    if (`` !== "" || `   ` !== "   ") return 1;
    if (`{ } // if ; return $` !== "{ } // if ; return $") return 2;
    let x = 1;
    if (`pre${x++}:${x++}post` !== 'pre1:2post' || x !== 3) return 3;
    if (`${{a: `inner ${3n}`}.a}` !== 'inner 3') return 4;
    if (`${true}${null}${undefined}${-0}` !== 'truenullundefined0') return 5;
    if (`\${x}\`\u{1f642}\x21` !== '${x}`🙂!') return 6;
    if (`first
second` !== 'first\nsecond') return 7;
    if (`a\
b` !== 'ab') return 8;
    if (`${x > 1 ? 'has' : 'no'} spaces ${'x' + 'y'}` !== 'has spaces xy') return 9;
    return 0;
}
