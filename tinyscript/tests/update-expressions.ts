function change(value: unknown) {
    const post = () => value++;
    const pre = () => --value;
    return [post(), pre(), value];
}

export function main() {
    let count = 1;
    if (++count == 2 && count === 2) {
        if (count++ + ++count !== 6 || --count !== 3 || count-- !== 3 || count !== 2) return 1;
    } else return 2;
    const text = change("4");
    if (text[0] !== 4 || text[1] !== 4 || text[2] !== 4) return 3;
    const large = change(9007199254740993n);
    if (large[0] !== 9007199254740993n || large[1] !== large[0] || large[2] !== large[0]) return 4;
    const zero = change(-0);
    if (1 / zero[0] !== -Infinity || 1 / zero[1] !== Infinity) return 5;
    let wide: unknown = true;
    if (wide++ !== 1 || ++wide !== 3) return 6;
    if (+ +count !== 2 || - -count !== 2 || count !== 2) return 7;
    return 0;
}
