let trace = "";
function see(x) { trace += x; return x; }
function route(event) {
    switch (see(event)) {
        case see("open"): trace += "A"; break;
        default: trace += "B";
        case see("retry"): trace += "C";
        case see("close"): trace += "D"; break;
        case see("close"): return "unreachable";
    }
    return trace;
}

export function main() {
    if (route("retry") !== "retryopenretryCD") return 1;
    trace = "";
    if (route("missing") !== "missingopenretryclosecloseBCD") return 2;
    if (classify(-2) !== 100 || classify(-1) !== 200 || classify(-0) !== 300 ||
        classify(1) !== 400 || classify(2) !== 600 || classify(2.5) !== 400 ||
        classify(NaN) !== 400 || classify(Infinity) !== 400 || classify(4294967294) !== 400 ||
        classify("0") !== 400 || classify(false) !== 400 || classify(null) !== 400) return 6;
    let exits = 0;
    for (let i=0; i<4; i++) {
        switch (i) {
            case 0:
                try { break; } finally { exits++; }
            case 1:
                switch (i) { default: try { continue; } finally { exits++; } }
            default:
                exits += 10;
        }
        exits += 100;
    }
    if (exits !== 322) return 3;
    try {
        switch ("get") {
            case "put": let saved = 1; break;
            case "get": return saved;
        }
    } catch (e) { if (e.name !== "ReferenceError") return 4; }
    switch (1) {
        case 1: return 0;
        default: return 5;
    }
}

export function classify(code) {
    switch (code) {
        case -2: return 100;
        case -1: return 200;
        case 0: return 300;
        default: return 400;
        case -1: return 500;
        case 2: return 600;
    }
}
