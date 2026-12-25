// Preserve catches and finally work across calls; a guest rejection leaves calls reusable.
function pending(remaining) {
    if (remaining === 0) return 7;
    return 1 + pending(remaining - 1);
}

function reject(remaining) {
    if (remaining === 0) throw new RangeError('declined');
    return 1 + reject(remaining - 1);
}

export function main() {
    let finalized = 0, order = 0, caught = false;
    function settle(remaining) {
        try {
            if (remaining === 0) throw new Error('declined');
            return settle(remaining - 1);
        } catch (error) {
            if (remaining !== 3) throw error;
            return error.message === 'declined' ? pending(20) : -1;
        } finally {
            ++finalized;
            order = order * 10 + remaining;
        }
    }
    const handled = settle(5);
    try {
        try { reject(48); }
        finally { ++finalized; }
    } catch (error) {
        caught = error instanceof RangeError && error.message === 'declined';
    }
    const fresh = (value) => pending(value) + 1;
    return [handled, finalized, order, caught, fresh(96), settle(3), finalized];
}
