function choose(a, b) {
    if (a)
        if (b) return 1;
        else return 2;
    else if (b) return 3;
    else return 4;
}

export function main() {
    if (choose(1,1) !== 1 || choose(1,0) !== 2 ||
        choose(0,1) !== 3 || choose(0,0) !== 4) return 1;
    let n = 0;
    for (let i = 0; i < 10; i++)
        if (i < 3) continue;
        else if (i > 6) break;
        else n += i;
    if (n !== 18) return 2;
    while (n > 15) n--;
    do n++; while (false)
    if (n !== 16) return 3;
    let limit = 0;
    do {
        n--;
        if (n > 14) continue;
        limit++;
        if (limit === 2) break;
    } while (n !== 0)
    if (n !== 13 || limit !== 2) return 4;
    if (false); else if (true) { n += 3; }
    if (n !== 16) return 5;
    return 0;
}
