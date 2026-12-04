export function main() {
    const isInteger = Number.isInteger, same = Object.is;
    return isInteger(3) && !isInteger(3.25) && same(NaN, NaN) && !same(0, -0) ? 0 : 1;
}
