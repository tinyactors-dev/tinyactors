export function main() {
    const event = JSON.parse('{"event":"closed","delays":[7,37,null],"ack":false,"meta":{"retry":true}}');
    if (event.event !== "closed" || event.delays[1] !== 37 || event.delays[2] !== null || event.ack !== false || !event.meta.retry) return 1;
    const dup = JSON.parse('{"__proto__":{"p":1},"2":"two","x":2,"1":"one","x":3}');
    if (dup.x !== 3 || !Object.hasOwn(dup, "__proto__") || dup.p !== undefined || dup.__proto__.p !== 1) return 2;
    if (String(Object.keys(dup)) !== "1,2,__proto__,x") return 3;
    if (JSON.parse('"\\ud800x\\udfff"') !== "\ud800x\udfff" || JSON.parse('"\\b\\r\\n\\t\\f\\/\\"\\\\"') !== "\b\r\n\t\f/\"\\") return 4;
    if (1 / JSON.parse("-0") !== -Infinity || JSON.parse("1e400") !== Infinity || JSON.parse("9007199254740993") !== 9007199254740992) return 5;
    if (JSON.parse(123n) !== 123 || JSON.parse(false) !== false || JSON.parse(null) !== null || JSON.parse("[[]]", 42)[0][0] !== undefined) return 6;
    if (JSON.parse(" \n\t\r1.25E-2 ") !== 0.0125 || JSON.parse('"𐀀"') !== "𐀀") return 7;
    return 0;
}
