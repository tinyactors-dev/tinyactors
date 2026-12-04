function read(text: string): number { return Number(text); }

export function main() {
    if (read("0.1") !== 0.1 || +" 1.e-1 " !== .1) return 1;
    if (Number(" \uFEFF-0\u3000") !== 0 || 1 / Number("-1e-500") !== -Infinity) return 2;
    if (Number("0008") !== 8 || Number("0xff") !== 255 || Number("0O77") !== 63 || Number("0B101") !== 5) return 3;
    if (Number("") !== 0 || Number("\n") !== 0 || Number("+Infinity") !== Infinity) return 4;
    if (!Number.isNaN(Number("1_2")) || !Number.isNaN(Number("-0x12")) || !Number.isNaN(Number("1e"))) return 5;
    if (Number("4.9406564584124654e-324") !== Number.MIN_VALUE || read("2e-324") !== 0) return 6;
    if (Number("1.7976931348623157e308") !== Number.MAX_VALUE || read("1.7976931348623159e308") !== Infinity) return 7;
    if (Number("1.00000000000000011102230246251565404236316680908203125") !== 1) return 8;
    if (Number("1.000000000000000111022302462515654042363166809082031251") !== 1 + Number.EPSILON) return 9;
    if (1_2.3_4e1_2 !== Number("12340000000000") || 9007199254740993 !== 9007199254740992) return 10;
    if ("abc".charAt(" 2 ") !== "c" || Math.max(" 4e2 ", 399) !== 400) return 11;
    return 0;
}
