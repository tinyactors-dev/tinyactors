export function main() {
    // Decomposed and precomposed identifiers are distinct. Unicode escapes
    // denote the exact same scalar as its raw UTF-8 spelling.
    let café = 2;
    let café = 3;
    let \u{10400} = 4;
    let x\u200c\u200d = 5;
    let object = { \u0069f: 6, 県: 7 };
    // A binding is found by its code points: a pattern's escaped name, read raw by a closure.
    const { b\u{63} } = { bc: 8 };
    const read = () => bc;
    return caf\u00e9 + cafe\u0301 + 𐐀 + x‌‍ + object.if + object.\u770c + read();
}
