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
    if (JSON.stringify(event) !== '{"event":"closed","delays":[7,37,null],"ack":false,"meta":{"retry":true}}') return 8;
    if (JSON.stringify(dup) !== '{"1":"one","2":"two","__proto__":{"p":1},"x":3}') return 9;
    if (JSON.stringify([NaN, Infinity, -Infinity, -0, undefined, Symbol("x")]) !== '[null,null,null,0,null,null]') return 10;
    if (JSON.stringify(undefined) !== undefined || JSON.stringify(Symbol("s")) !== undefined) return 11;
    const shared = {x: 4, missing: undefined};
    if (JSON.stringify([shared, shared]) !== '[{"x":4},{"x":4}]') return 12;
    if (JSON.stringify({a: ["b"]}, null, 2) !== '{\n  "a": [\n    "b"\n  ]\n}') return 13;
    if (JSON.stringify("\ud800\ud800\udc00\udfff\n\t\\\"") !== '"\\ud800𐀀\\udfff\\n\\t\\\\\\""') return 14;
    if (JSON.stringify(dup, ["x", 2, "2", false, "x", "__proto__", "p"]) !== '{"x":3,"2":"two","__proto__":{"__proto__":{"__proto__":null},"p":1}}') return 15;
    const record = Object.create({inherited: 7});
    record.a = 2;
    if (JSON.stringify(record, ["inherited", "a"]) !== '{"inherited":7,"a":2}') return 16;
    if (JSON.stringify(new Map()) !== "{}" || JSON.stringify([1], [], "abcdefghijk") !== '[\nabcdefghij1\n]') return 17;
    return 0;
}
