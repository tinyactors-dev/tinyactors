// Dispatch decoded telemetry event tags and accumulate their delivery costs.
function cost(tag) {
    switch (tag) {
        case 0: return 18;
        case 1: return 31;
        case 2: return 9;
        case 3: return 14;
        case 4: return 28;
        case 5: return 12;
        case 6: return 33;
        case 7: return 46;
        case 8: return 8;
        case 9: return 21;
        case 10: return 11;
        case 11: return 35;
        default: return 2;
    }
}

export function main() {
    let total = 0;
    let tag = 0;
    for (let i = 0; i < 100000; ++i) {
        total += cost(tag);
        tag += 5;
        if (tag >= 13) tag -= 13;
    }
    return total;
}
