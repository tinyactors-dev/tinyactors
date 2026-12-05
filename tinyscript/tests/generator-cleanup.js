export function* nested() {
    try {
        try {
            yield 11;
            return 7;
        } finally {
            yield 22;
        }
    } finally {
        yield 33;
    }
}

export function* override() {
    try {
        return 17;
    } finally {
        const answer = yield 4;
        throw answer + 1;
    }
}

export function* clock() {
    try {
        yield 1;
    } finally {
        const time = Date.now();
        yield time;
    }
}

export function* loops() {
    let count = 0;
    for (let i = 0; i < 4; i++) {
        try {
            try {
                if (i < 2) { continue; }
                break;
            } finally {
                count += 1;
                yield count;
            }
        } finally {
            count += 10;
            yield count;
        }
    }
    return count;
}

export function* replaceReturn() {
    let count = 0;
    while (count < 2) {
        try {
            return 71;
        } finally {
            count += 1;
            continue;
        }
    }
    return count;
}

export function* operand() {
    try {
        let n = 6 + (yield 1);
        while ((yield n) > 0) { n += 1; }
        return n;
    } finally {
        yield 99;
    }
}

export function* empty() {
    try { return; } finally { yield 8; }
}

export function* recover() {
    try {
        try {
            yield 1;
            throw 3;
        } catch (reason) {
            const answer = yield reason;
            if (answer > 0) { throw reason + answer; }
            return reason;
        } finally {
            yield 9;
        }
    } catch (outer) {
        return outer + 10;
    }
}

export function* ignore() {
    try {
        yield 1;
    } catch {
        yield 2;
    }
    return 3;
}

export function* choose() {
    try {
        const first = yield 1;
        const second = first ? yield 2 : yield 3;
        return second && (second > 0 ? 7 : 9);
    } finally {
        yield 4;
    }
}

// yield* in the body the host runs: values go to the host, its next, return and throw to the inner iterator.
function* ledger() {
    try {
        const sent = yield 1;
        yield sent * 2;
        return 5;
    } finally {
        yield 99;
    }
}

export function* delegate() {
    const result = yield* ledger();
    return result + 100;
}

export function* delegateArray() {
    yield* [3, 4];
    return 7;
}
