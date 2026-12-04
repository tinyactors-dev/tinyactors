export function main() {
    // Decomposed and precomposed identifiers are distinct. Unicode escapes
    // denote the exact same scalar as its raw UTF-8 spelling.
    let café = 2;
    let café = 3;
    let \u{10400} = 4;
    let x\u200c\u200d = 5;
    let object = { \u0069f: 6, 県: 7 };
    return caf\u00e9 + cafe\u0301 + 𐐀 + x‌‍ + object.if + object.\u770c;
}
