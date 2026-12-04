function total(left: bigint, right: bigint): bigint {
    return left * right + 1n;
}

export function main(): void {
    let count: bigint = 9007199254740993n;
    count += 0xff_ffn;

    console.log(total(count, -2n));
    console.log(count);
    if (-2n > -3n && 0b101n === 0o5n && -1n !== 1n && 1n !== 1 && true !== false) {
        console.log(0n);
    }
    console.log(-1n);
    console.log(18446744073709551616n * 18446744073709551616n - 1n);
}
