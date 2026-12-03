function nextRetry(elapsed, attempt) {
    let delay = 1;
    if (attempt === 1) {
        delay = 2;
    }
    if (attempt === 2) {
        delay = 4;
    }
    if (attempt > 2) {
        delay = 8;
    }
    if (elapsed + delay >= 30) {
        return 30;
    }
    return elapsed + delay;
}

export function main() {
    let total = 0;
    let elapsed = 0;
    let attempt = 0;
    for (let event = 0; event < 300000; event++) {
        elapsed = nextRetry(elapsed, attempt);
        attempt++;
        if (elapsed === 30) {
            elapsed = 0;
            attempt = 0;
        }
        total += elapsed;
    }
    return total;
}
