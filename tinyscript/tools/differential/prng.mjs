// Deterministic randomness and cross products for the differential tester. Every case a suite
// makes is a function of (seed, index): the product suites decode the index as a mixed-radix
// number over their lists, and the generated suites seed a PRNG with hash(seed, index), so
// `--seed S --repro suite:I` makes the same program again.

// mulberry32: a 32-bit state, enough for test generation and identical on every engine.
export function mulberry32(seed) {
    let state = seed >>> 0;
    return () => {
        state = (state + 0x6d2b79f5) >>> 0;
        let t = state;
        t = Math.imul(t ^ (t >>> 15), t | 1);
        t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
        return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
}

// FNV-1a over a string's UTF-16 code units: seeds derived from names and numbers.
export function hash(...parts) {
    let h = 0x811c9dc5;
    for (const ch of parts.join('\u0000')) {
        h ^= ch.charCodeAt(0);
        h = Math.imul(h, 0x01000193) >>> 0;
    }
    return h >>> 0;
}

export class Random {
    constructor(seed) { this.next = mulberry32(seed); }
    int(n) { return Math.floor(this.next() * n); }
    range(lo, hi) { return lo + this.int(hi - lo + 1); }
    pick(list) { return list[this.int(list.length)]; }
    chance(p) { return this.next() < p; }
}

// The number of tuples in the product of the lists.
export const productSize = (lists) => lists.reduce((n, list) => n * list.length, 1);

// The index-th tuple of the product, the last list varying fastest.
export function productAt(lists, index) {
    const tuple = new Array(lists.length);
    let rest = index;
    for (let i = lists.length - 1; i >= 0; i--) {
        tuple[i] = lists[i][rest % lists[i].length];
        rest = Math.floor(rest / lists[i].length);
    }
    return tuple;
}

// Every tuple of the product, in index order.
export function* product(...lists) {
    const total = productSize(lists);
    for (let index = 0; index < total; index++) yield productAt(lists, index);
}

// A suite made of families, each the product of its own lists: [name, lists, build]. The index runs
// through the families in order; build(tuple, index) gets the family's tuple.
export function families(list) {
    const sizes = list.map(([, lists]) => productSize(lists));
    return {
        size: () => sizes.reduce((a, b) => a + b, 0),
        at(index) {
            let rest = index;
            for (let i = 0; i < list.length; i++) {
                if (rest < sizes[i]) return { family: list[i][0], tuple: productAt(list[i][1], rest), build: list[i][2] };
                rest -= sizes[i];
            }
            throw new RangeError(`index ${index} is past the suite's ${index - rest} cases`);
        },
    };
}

const gcd = (a, b) => (b === 0 ? a : gcd(b, a % b));

// `count` distinct indices of 0..total-1, spread evenly: a seeded start and a stride coprime to
// total near total/count, so a small sample still reaches every list's every entry when it can.
export function stride(total, count, seed) {
    if (count >= total) return Array.from({ length: total }, (_, i) => i);
    const random = new Random(hash('stride', seed, total));
    let step = Math.max(1, Math.floor(total / count)) + random.int(7);
    while (gcd(step, total) !== 1) step++;
    const start = random.int(total);
    return Array.from({ length: count }, (_, i) => (start + i * step) % total);
}
