function anonymous(x
) {
if (x) null.boom;
return x;
}
// anonymous as tests/linked-parity.js has it, called to throw: tests/cli.sh compares the position
// with its twin's, compiled at run time (tests/linked-parity-throw.js).
export function main() {
    return anonymous(1);
}
