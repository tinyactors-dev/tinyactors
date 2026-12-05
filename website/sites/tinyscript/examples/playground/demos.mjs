// The three curated playground demos:
//   1. orders    — bench/profiles/orders.js (kitchen sink)
//   2. raytracer — precompiled 3D raytracer rendering the tinyscript ant
//   3. ledger    — data/memory-heavy invoice indexer with GC churn

export const demos = [
  {
    id: 'orders',
    name: 'Order book',
    kind: 'Kitchen sink',
    runs: 20,
    summary: 'RegExp wire parsing, generators, async generators, Proxy/Reflect ledger, and new Function pricing rules.',
    source: `/* The execution profiles' program (bench/profiles/orders.js): an order book and
 * trading desk. Events arrive as JSON text carrying compact wire strings parsed
 * with RegExp, settled asynchronously through an async generator racing a
 * timeout (Promise.race + for await), audited behind a Proxy via Reflect, and
 * priced with rules compiled dynamically via new Function + Reflect.apply. */

const TAG_PATTERN = /^ORD-(\\d+)@([a-z]{2})$/;
const LINE_PATTERN = /([a-z]+-\\d+):(\\d+)x(\\d+)/g;
const PAY_PATTERN = /^pay#(\\d+)\\/(fast|slow)$/;
const REGIONS = ["us", "eu", "ap"];
const STRATEGIES = ["maker", "taker", "vwap"];

const STRATEGY_RULES = {
    maker:
        "let gross = 0, qty = 0;" +
        "for (let i = 0; i < lines.length; i++) {" +
        "  gross += lines[i].quantity * lines[i].price;" +
        "  qty += lines[i].quantity;" +
        "}" +
        "const regionAdj = region === 'eu' ? 7 : region === 'ap' ? 11 : 3;" +
        "return gross - ((gross * 2) >> 10) + qty * regionAdj;",
    taker:
        "let gross = 0, peak = 0;" +
        "for (let i = 0; i < lines.length; i++) {" +
        "  const value = lines[i].quantity * lines[i].price;" +
        "  gross += value;" +
        "  if (value > peak) peak = value;" +
        "}" +
        "return gross + ((gross * 5) >> 10) + (peak >> 4);",
    vwap:
        "let gross = 0, qty = 0;" +
        "for (let i = 0; i < lines.length; i++) {" +
        "  gross += lines[i].quantity * lines[i].price;" +
        "  qty += lines[i].quantity;" +
        "}" +
        "return gross + (qty > 0 ? Math.floor(gross / qty) : 0);",
};

const AGGREGATE_RULE =
    "let revenue = 0, unpaid = 0;" +
    "for (let i = 0; i < closed.length; i++) {" +
    "  const order = closed[i];" +
    "  revenue += order.total;" +
    "  if (order.paid < order.total) unpaid += 1;" +
    "}" +
    "return revenue + unpaid * 13 + audit.reads * 2 + audit.writes * 3 + audit.checks * 5 + audit.deletes * 7;";

let book = fresh();
const strategies = {};
let aggregateFn = null;

function fresh() {
    const open = {};
    const audit = {reads: 0, writes: 0, checks: 0, deletes: 0};
    const ledger = new Proxy(open, {
        get(target, key) {
            audit.reads += 1;
            return Reflect.get(target, key);
        },
        set(target, key, value) {
            if (!value || typeof value !== "object" || value.paid < 0) return false;
            audit.writes += 1;
            return Reflect.set(target, key, value);
        },
        has(target, key) {
            audit.checks += 1;
            return Reflect.has(target, key);
        },
        deleteProperty(target, key) {
            audit.deletes += 1;
            return Reflect.deleteProperty(target, key);
        },
    });
    return {
        open,
        ledger,
        audit,
        closed: [],
        pending: [],
        settled: 0,
        rebates: 0,
        timedOut: 0,
        dropped: 0,
    };
}

function strategyFor(name) {
    let fn = strategies[name];
    if (fn === undefined) {
        const rule = STRATEGY_RULES[name] || STRATEGY_RULES.maker;
        fn = new Function("lines", "region", rule);
        strategies[name] = fn;
    }
    return fn;
}

function aggregator() {
    if (aggregateFn === null) {
        aggregateFn = new Function("closed", "audit", AGGREGATE_RULE);
    }
    return aggregateFn;
}

function parseLines(spec) {
    const lines = [];
    LINE_PATTERN.lastIndex = 0;
    let match;
    while ((match = LINE_PATTERN.exec(spec)) !== null) {
        lines.push({sku: match[1], quantity: Number(match[2]), price: Number(match[3])});
    }
    return lines;
}

async function* settlementSteps(orderID, amount, slow) {
    const answer = new Promise((resolve) => resolve(amount));
    const timeout = new Promise((resolve) => resolve(-1));
    const settled = await Promise.race(slow ? [timeout, answer] : [answer, timeout]);
    yield {kind: "settlement", order: orderID, amount: settled};
    if (settled >= 0) {
        const rebate = await Promise.resolve((settled * 3) >> 10);
        yield {kind: "cleared", order: orderID, rebate};
    }
}

async function settle(orderID, amount, slow) {
    for await (const step of settlementSteps(orderID, amount, slow)) {
        if (step.kind === "settlement") {
            if (step.amount < 0 || !(step.order in book.ledger)) {
                book.timedOut += 1;
            } else {
                const order = book.ledger[step.order];
                order.paid += step.amount;
                book.settled += step.amount;
            }
        } else if (step.kind === "cleared" && step.order in book.ledger) {
            book.rebates += step.rebate;
        }
    }
}

function apply(event) {
    switch (event.type) {
        case "placed": {
            const tag = TAG_PATTERN.exec(event.tag);
            const lines = parseLines(event.spec);
            if (tag === null || lines.length === 0) {
                book.dropped += 1;
                return;
            }
            const id = "o" + tag[1];
            book.ledger[id] = {
                id,
                region: tag[2],
                strategy: event.strategy,
                lines,
                paid: 0,
            };
            return;
        }
        case "paid": {
            const parsed = PAY_PATTERN.exec(event.wire);
            if (parsed === null) {
                book.dropped += 1;
                return;
            }
            book.pending.push(settle(event.order, Number(parsed[1]), parsed[2] === "slow"));
            return;
        }
        case "shipped": {
            if (!(event.order in book.ledger)) {
                book.dropped += 1;
                return;
            }
            const order = book.ledger[event.order];
            delete book.ledger[event.order];
            const priced = Reflect.apply(strategyFor(order.strategy), null, [order.lines, order.region]);
            book.closed.push({
                id: order.id,
                region: order.region,
                strategy: order.strategy,
                total: priced,
                paid: order.paid,
                skus: order.lines.map((line) => line.sku).sort().join(","),
            });
            return;
        }
    }
}

export function deliver(text) {
    if (typeof text !== "string" || text.length === 0) return Object.keys(book.open).length;
    apply(JSON.parse(text));
    return Object.keys(book.open).length;
}

export function summary() {
    const score = Reflect.apply(aggregator(), null, [book.closed, book.audit]);
    const pending = Object.values(book.open).reduce((sum, order) => sum + order.lines.length, 0);
    return score + book.settled * 3 + book.rebates * 5 + book.timedOut * 7 + book.dropped * 11 + pending * 17 + JSON.stringify(book.closed).length;
}

function generator(seed) {
    let state = seed >>> 0;
    return (limit) => {
        state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
        return state % limit;
    };
}

function* eventSequence(seed) {
    const next = generator(seed);
    for (let index = 0; index < 100; ++index) {
        const number = index >> 2;
        const order = "o" + number;
        switch (index & 3) {
            case 0: {
                const parts = [];
                for (let i = next(4) + 1; i > 0; --i) {
                    parts.push("sku-" + next(50) + ":" + (next(5) + 1) + "x" + (next(9000) + 100));
                }
                yield {
                    type: "placed",
                    tag: "ORD-" + number + "@" + REGIONS[next(REGIONS.length)],
                    strategy: STRATEGIES[next(STRATEGIES.length)],
                    spec: parts.join(";"),
                };
                break;
            }
            case 1:
            case 2:
                yield {
                    type: "paid",
                    order,
                    wire: "pay#" + next(20000) + "/" + (next(4) === 0 ? "slow" : "fast"),
                };
                break;
            default:
                yield {type: "shipped", order};
                break;
        }
    }
}

export async function main() {
    book = fresh();
    for (const item of eventSequence(1)) deliver(JSON.stringify(item));
    await Promise.all(book.pending);
    return summary();
}
`,
  },
  {
    id: 'raytracer',
    name: 'Ant raytracer',
    kind: 'Numerical',
    runs: 1,
    summary: 'Raytraces the precompiled 3D tinyscript ant with shadows, specular highlights, and reflections, displayed live.',
    source: `/* Raytraces the tinyscript ant on its #F0DB4F studio floor using precompiled
 * 3D sphere and capsule geometry: primary rays, hard/soft shadow rays, glossy
 * chitin reflections, yellow floor bounce light, and base64 RGB output shown
 * live on the playground canvas. */

const WIDTH = 64;
const HEIGHT = 64;
const MAT_CHITIN = 0;
const MAT_GREEN = 1;

// Precompiled 3D ant geometry matching logo-mark.svg:
// spheres: [x, y, z, radius, material]
// World space: x right, y up (floor at y = 0), z toward camera (down on screen).
const SPHERES = [
    // Head (espresso chitin)
    -0.08, 0.36, -0.58, 0.25, MAT_CHITIN,
    // Compound eyes (tinyactors forest green #265E47)
    -0.31, 0.41, -0.60, 0.085, MAT_GREEN,
     0.15, 0.41, -0.56, 0.085, MAT_GREEN,
    // Mandibles (forest green pincers curving forward)
    -0.17, 0.30, -0.86, 0.09, MAT_GREEN,
     0.03, 0.30, -0.85, 0.09, MAT_GREEN,
    // Antenna club tips (forest green)
    -0.66, 0.28, -1.14, 0.095, MAT_GREEN,
     0.58, 0.28, -1.08, 0.095, MAT_GREEN,
    // Thorax / mesosoma (articulated oval)
    -0.05, 0.33, -0.22, 0.20, MAT_CHITIN,
    -0.02, 0.31, -0.02, 0.17, MAT_CHITIN,
    // Petiole / waist
     0.04, 0.27,  0.17, 0.11, MAT_CHITIN,
    // Gaster / abdomen (large glossy ellipsoid tilted bottom-right)
     0.22, 0.35,  0.40, 0.27, MAT_CHITIN,
     0.36, 0.37,  0.56, 0.29, MAT_CHITIN,
     0.46, 0.32,  0.70, 0.22, MAT_CHITIN,
];

// Capsules: [ax, ay, az, bx, by, bz, radius, material]
const CAPSULES = [
    // Antennae (2 segments each)
    -0.22, 0.38, -0.76, -0.40, 0.36, -0.98, 0.036, MAT_CHITIN,
    -0.40, 0.36, -0.98, -0.62, 0.27, -1.13, 0.034, MAT_CHITIN,
     0.08, 0.38, -0.74,  0.28, 0.36, -0.94, 0.036, MAT_CHITIN,
     0.28, 0.36, -0.94,  0.54, 0.27, -1.08, 0.034, MAT_CHITIN,
    // Front-left leg
    -0.22, 0.30, -0.24, -0.56, 0.24, -0.46, 0.044, MAT_CHITIN,
    -0.56, 0.24, -0.46, -0.78, 0.06, -0.82, 0.038, MAT_CHITIN,
    // Front-right leg
     0.14, 0.30, -0.22,  0.48, 0.24, -0.40, 0.044, MAT_CHITIN,
     0.48, 0.24, -0.40,  0.76, 0.06, -0.72, 0.038, MAT_CHITIN,
    // Mid-left leg
    -0.20, 0.27, -0.02, -0.60, 0.20, -0.06, 0.046, MAT_CHITIN,
    -0.60, 0.20, -0.06, -1.02, 0.05,  0.26, 0.038, MAT_CHITIN,
    // Mid-right leg
     0.14, 0.27, -0.02,  0.58, 0.20, -0.02, 0.046, MAT_CHITIN,
     0.58, 0.20, -0.02,  1.06, 0.05,  0.20, 0.038, MAT_CHITIN,
    // Rear-left leg
    -0.06, 0.25,  0.18, -0.34, 0.20,  0.46, 0.046, MAT_CHITIN,
    -0.34, 0.20,  0.46, -0.58, 0.05,  1.06, 0.038, MAT_CHITIN,
    // Rear-right leg
     0.44, 0.27,  0.34,  0.80, 0.22,  0.52, 0.048, MAT_CHITIN,
     0.80, 0.22,  0.52,  1.02, 0.05,  1.04, 0.040, MAT_CHITIN,
];

// Precompute capsule segment vectors and inverse squared lengths once.
const CAP_COUNT = CAPSULES.length / 8;
const CAP_DATA = new Array(CAP_COUNT * 12);
for (let i = 0; i < CAP_COUNT; i++) {
    const o = i * 8;
    const ax = CAPSULES[o], ay = CAPSULES[o + 1], az = CAPSULES[o + 2];
    const bx = CAPSULES[o + 3], by = CAPSULES[o + 4], bz = CAPSULES[o + 5];
    const dx = bx - ax, dy = by - ay, dz = bz - az;
    const len2 = dx * dx + dy * dy + dz * dz;
    const d = i * 12;
    CAP_DATA[d] = ax; CAP_DATA[d + 1] = ay; CAP_DATA[d + 2] = az;
    CAP_DATA[d + 3] = dx; CAP_DATA[d + 4] = dy; CAP_DATA[d + 5] = dz;
    CAP_DATA[d + 6] = 1 / len2;
    CAP_DATA[d + 7] = CAPSULES[o + 6];
    CAP_DATA[d + 8] = CAPSULES[o + 6] * CAPSULES[o + 6];
    CAP_DATA[d + 9] = CAPSULES[o + 7];
    CAP_DATA[d + 10] = 0;
    CAP_DATA[d + 11] = 0;
}

const SPH_COUNT = SPHERES.length / 5;
const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Studio key light (normalized)
const LX = -0.48;
const LY = 0.78;
const LZ = -0.40;

// Camera: elevated 3/4 top-down studio angle
const CAM_X = -0.14;
const CAM_Y = 2.85;
const CAM_Z = 0.85;

// Scratch registers for zero-allocation numerical ray intersection & shading.
let hitT = 0, hitMat = -1, hitNx = 0, hitNy = 1, hitNz = 0;
let outR = 0, outG = 0, outB = 0;

function hitBounds(ox, oy, oz, dx, dy, dz, maxT) {
    let tmin = 0.001;
    let tmax = maxT;
    if (dx !== 0) {
        const inv = 1 / dx;
        let t1 = (-1.20 - ox) * inv;
        let t2 = (1.20 - ox) * inv;
        if (t1 > t2) { const tmp = t1; t1 = t2; t2 = tmp; }
        if (t1 > tmin) tmin = t1;
        if (t2 < tmax) tmax = t2;
        if (tmin > tmax) return false;
    } else if (ox < -1.20 || ox > 1.20) return false;

    if (dy !== 0) {
        const inv = 1 / dy;
        let t1 = (0.0 - oy) * inv;
        let t2 = (0.78 - oy) * inv;
        if (t1 > t2) { const tmp = t1; t1 = t2; t2 = tmp; }
        if (t1 > tmin) tmin = t1;
        if (t2 < tmax) tmax = t2;
        if (tmin > tmax) return false;
    } else if (oy < 0.0 || oy > 0.78) return false;

    if (dz !== 0) {
        const inv = 1 / dz;
        let t1 = (-1.32 - oz) * inv;
        let t2 = (1.24 - oz) * inv;
        if (t1 > t2) { const tmp = t1; t1 = t2; t2 = tmp; }
        if (t1 > tmin) tmin = t1;
        if (t2 < tmax) tmax = t2;
        if (tmin > tmax) return false;
    } else if (oz < -1.32 || oz > 1.24) return false;
    return true;
}

function anyHitAnt(ox, oy, oz, dx, dy, dz, maxT) {
    if (!hitBounds(ox, oy, oz, dx, dy, dz, maxT)) return false;

    for (let i = 0; i < SPH_COUNT; i++) {
        const o = i * 5;
        const rx = ox - SPHERES[o], ry = oy - SPHERES[o + 1], rz = oz - SPHERES[o + 2];
        const r = SPHERES[o + 3];
        const b = rx * dx + ry * dy + rz * dz;
        const c = rx * rx + ry * ry + rz * rz - r * r;
        const disc = b * b - c;
        if (disc > 0) {
            const t = -b - Math.sqrt(disc);
            if (t > 0.001 && t < maxT) return true;
        }
    }

    for (let i = 0; i < CAP_COUNT; i++) {
        const d = i * 12;
        const ax = CAP_DATA[d], ay = CAP_DATA[d + 1], az = CAP_DATA[d + 2];
        const bax = CAP_DATA[d + 3], bay = CAP_DATA[d + 4], baz = CAP_DATA[d + 5];
        const invBa = CAP_DATA[d + 6];
        const r2 = CAP_DATA[d + 8];

        const oax = ox - ax, oay = oy - ay, oaz = oz - az;
        const bard = bax * dx + bay * dy + baz * dz;
        const baoa = bax * oax + bay * oay + baz * oaz;
        const rdoa = dx * oax + dy * oay + dz * oaz;
        const oaoa = oax * oax + oay * oay + oaz * oaz;

        const a = 1 - bard * bard * invBa;
        const b = rdoa - baoa * bard * invBa;
        const c = oaoa - baoa * baoa * invBa - r2;
        let h = b * b - a * c;
        if (h >= 0) {
            let t = (-b - Math.sqrt(h)) / a;
            const y = baoa + t * bard;
            if (y > 0 && y * invBa < 1) {
                if (t > 0.001 && t < maxT) return true;
            } else {
                const ocx = y <= 0 ? oax : ox - ax - bax;
                const ocy = y <= 0 ? oay : oy - ay - bay;
                const ocz = y <= 0 ? oaz : oz - az - baz;
                const bc = dx * ocx + dy * ocy + dz * ocz;
                const cc = ocx * ocx + ocy * ocy + ocz * ocz - r2;
                h = bc * bc - cc;
                if (h >= 0) {
                    t = -bc - Math.sqrt(h);
                    if (t > 0.001 && t < maxT) return true;
                }
            }
        }
    }
    return false;
}

function intersectAnt(ox, oy, oz, dx, dy, dz, maxT) {
    if (!hitBounds(ox, oy, oz, dx, dy, dz, maxT)) return false;
    let bestT = maxT;
    let mat = -1;
    let nx = 0, ny = 1, nz = 0;

    for (let i = 0; i < SPH_COUNT; i++) {
        const o = i * 5;
        const cx = SPHERES[o], cy = SPHERES[o + 1], cz = SPHERES[o + 2];
        const r = SPHERES[o + 3];
        const rx = ox - cx, ry = oy - cy, rz = oz - cz;
        const b = rx * dx + ry * dy + rz * dz;
        const c = rx * rx + ry * ry + rz * rz - r * r;
        const disc = b * b - c;
        if (disc > 0) {
            const t = -b - Math.sqrt(disc);
            if (t > 0.001 && t < bestT) {
                bestT = t;
                mat = SPHERES[o + 4];
                const invR = 1 / r;
                nx = (ox + dx * t - cx) * invR;
                ny = (oy + dy * t - cy) * invR;
                nz = (oz + dz * t - cz) * invR;
            }
        }
    }

    for (let i = 0; i < CAP_COUNT; i++) {
        const d = i * 12;
        const ax = CAP_DATA[d], ay = CAP_DATA[d + 1], az = CAP_DATA[d + 2];
        const bax = CAP_DATA[d + 3], bay = CAP_DATA[d + 4], baz = CAP_DATA[d + 5];
        const invBa = CAP_DATA[d + 6];
        const r = CAP_DATA[d + 7];
        const r2 = CAP_DATA[d + 8];

        const oax = ox - ax, oay = oy - ay, oaz = oz - az;
        const bard = bax * dx + bay * dy + baz * dz;
        const baoa = bax * oax + bay * oay + baz * oaz;
        const rdoa = dx * oax + dy * oay + dz * oaz;
        const oaoa = oax * oax + oay * oay + oaz * oaz;

        const a = 1 - bard * bard * invBa;
        const b = rdoa - baoa * bard * invBa;
        const c = oaoa - baoa * baoa * invBa - r2;
        let h = b * b - a * c;
        if (h >= 0) {
            let t = (-b - Math.sqrt(h)) / a;
            const y = baoa + t * bard;
            if (y > 0 && y * invBa < 1) {
                if (t > 0.001 && t < bestT) {
                    bestT = t;
                    mat = CAP_DATA[d + 9];
                    const frac = y * invBa;
                    const invR = 1 / r;
                    nx = (ox + dx * t - ax - bax * frac) * invR;
                    ny = (oy + dy * t - ay - bay * frac) * invR;
                    nz = (oz + dz * t - az - baz * frac) * invR;
                }
            } else {
                const ocx = y <= 0 ? oax : ox - ax - bax;
                const ocy = y <= 0 ? oay : oy - ay - bay;
                const ocz = y <= 0 ? oaz : oz - az - baz;
                const bc = dx * ocx + dy * ocy + dz * ocz;
                const cc = ocx * ocx + ocy * ocy + ocz * ocz - r2;
                h = bc * bc - cc;
                if (h >= 0) {
                    t = -bc - Math.sqrt(h);
                    if (t > 0.001 && t < bestT) {
                        bestT = t;
                        mat = CAP_DATA[d + 9];
                        const invR = 1 / r;
                        nx = (ocx + dx * t) * invR;
                        ny = (ocy + dy * t) * invR;
                        nz = (ocz + dz * t) * invR;
                    }
                }
            }
        }
    }

    if (mat < 0) return false;
    hitT = bestT; hitMat = mat; hitNx = nx; hitNy = ny; hitNz = nz;
    return true;
}

function shadeFloor(px, pz) {
    // Signature tinyscript yellow #F0DB4F with gentle studio vignette & cast shadow
    const dist2 = px * px + pz * pz;
    const vignette = Math.max(0.88, 1.0 - dist2 * 0.032);
    const shadow = anyHitAnt(px, 0.002, pz, LX, LY, LZ, 6.0) ? 0.56 : 1.0;
    const ao = anyHitAnt(px, 0.002, pz, 0.0, 1.0, 0.0, 0.55) ? 0.80 : 1.0;
    const k = vignette * shadow * ao;
    outR = 240 * k;
    outG = 219 * k;
    outB = 79 * k;
}

function trace(ox, oy, oz, dx, dy, dz, depth) {
    const gotHit = intersectAnt(ox, oy, oz, dx, dy, dz, 18.0);
    const floorT = dy < -0.0001 ? -oy / dy : -1;

    if (gotHit && (floorT < 0 || hitT < floorT)) {
        const t = hitT, mat = hitMat;
        const nx = hitNx, ny = hitNy, nz = hitNz;
        const px = ox + dx * t;
        const py = oy + dy * t;
        const pz = oz + dz * t;

        // Material albedo: #302A26 chitin or #265E47 forest green
        const baseR = mat === MAT_GREEN ? 42 : 50;
        const baseG = mat === MAT_GREEN ? 128 : 44;
        const baseB = mat === MAT_GREEN ? 92 : 39;

        const ndotl = Math.max(0, nx * LX + ny * LY + nz * LZ);
        const shadowed = ndotl > 0 && anyHitAnt(px + nx * 0.004, py + ny * 0.004, pz + nz * 0.004, LX, LY, LZ, 4.0);
        const diff = shadowed ? 0 : ndotl;

        // Blinn-Phong specular highlight on glossy chitin
        const hx = LX - dx, hy = LY - dy, hz = LZ - dz;
        const hInv = 1 / Math.sqrt(hx * hx + hy * hy + hz * hz);
        const ndoth = Math.max(0, (nx * hx + ny * hy + nz * hz) * hInv);
        const s2 = ndoth * ndoth;
        const s4 = s2 * s2;
        const s16 = s4 * s4 * s4 * s4;
        const spec = shadowed ? 0 : s16 * s4 * (mat === MAT_GREEN ? 165 : 135);

        // Warm yellow bounce from the #F0DB4F studio floor underneath
        const bounce = Math.max(0, -ny) * 0.24;
        // Cool studio rim light
        const fres = 1 - Math.max(0, -(nx * dx + ny * dy + nz * dz));
        const rim = fres * fres * fres * 0.22;

        let r = baseR * (0.34 + 0.88 * diff) + spec + 240 * bounce * 0.32 + 235 * rim * 0.16;
        let g = baseG * (0.34 + 0.88 * diff) + spec + 219 * bounce * 0.32 + 230 * rim * 0.16;
        let b = baseB * (0.34 + 0.88 * diff) + spec + 79 * bounce * 0.32 + 205 * rim * 0.16;

        if (depth === 0) {
            const dot = dx * nx + dy * ny + dz * nz;
            const rdx = dx - 2 * dot * nx;
            const rdy = dy - 2 * dot * ny;
            const rdz = dz - 2 * dot * nz;
            trace(px + nx * 0.004, py + ny * 0.004, pz + nz * 0.004, rdx, rdy, rdz, 1);
            const kr = mat === MAT_GREEN ? 0.18 : 0.14;
            r = r * (1 - kr) + outR * kr;
            g = g * (1 - kr) + outG * kr;
            b = b * (1 - kr) + outB * kr;
        }
        outR = r; outG = g; outB = b;
        return;
    }

    if (floorT > 0) {
        shadeFloor(ox + dx * floorT, oz + dz * floorT);
        return;
    }
    outR = 240; outG = 219; outB = 79;
}

function encodeBase64(bytes) {
    let out = "";
    const len = bytes.length;
    for (let i = 0; i < len; i += 3) {
        const a = bytes[i];
        const b = i + 1 < len ? bytes[i + 1] : 0;
        const c = i + 2 < len ? bytes[i + 2] : 0;
        out += B64[a >> 2]
            + B64[((a & 3) << 4) | (b >> 4)]
            + (i + 1 < len ? B64[((b & 15) << 2) | (c >> 6)] : "=")
            + (i + 2 < len ? B64[c & 63] : "=");
    }
    return out;
}

export function main() {
    // Camera basis looking from (CAM_X, CAM_Y, CAM_Z) toward (0.04, 0.18, -0.02)
    let fx = 0.04 - CAM_X, fy = 0.18 - CAM_Y, fz = -0.02 - CAM_Z;
    let fl = 1 / Math.sqrt(fx * fx + fy * fy + fz * fz);
    fx *= fl; fy *= fl; fz *= fl;

    // Right = normalize(forward x (0, 0, -1)) so top of image is -Z (head at top)
    let rx = fy * -1 - fz * 0;
    let ry = fz * 0 - fx * -1;
    let rz = fx * 0 - fy * 0;
    let rl = 1 / Math.sqrt(rx * rx + ry * ry + rz * rz);
    rx *= rl; ry *= rl; rz *= rl;

    // Up = right x forward
    const ux = ry * fz - rz * fy;
    const uy = rz * fx - rx * fz;
    const uz = rx * fy - ry * fx;

    const bytes = new Array(WIDTH * HEIGHT * 3);
    let pos = 0;
    let hash = 2166136261;
    const scale = 0.56;

    for (let py = 0; py < HEIGHT; py++) {
        const v = (1 - 2 * (py + 0.5) / HEIGHT) * scale;
        for (let px = 0; px < WIDTH; px++) {
            const u = (2 * (px + 0.5) / WIDTH - 1) * scale;
            let dx = fx + u * rx + v * ux;
            let dy = fy + u * ry + v * uy;
            let dz = fz + u * rz + v * uz;
            const inv = 1 / Math.sqrt(dx * dx + dy * dy + dz * dz);
            dx *= inv; dy *= inv; dz *= inv;

            trace(CAM_X, CAM_Y, CAM_Z, dx, dy, dz, 0);
            const cr = outR < 0 ? 0 : outR > 255 ? 255 : (outR | 0);
            const cg = outG < 0 ? 0 : outG > 255 ? 255 : (outG | 0);
            const cb = outB < 0 ? 0 : outB > 255 ? 255 : (outB | 0);

            bytes[pos++] = cr;
            bytes[pos++] = cg;
            bytes[pos++] = cb;
            hash = Math.imul(hash ^ cr, 16777619) >>> 0;
            hash = Math.imul(hash ^ cg, 16777619) >>> 0;
            hash = Math.imul(hash ^ cb, 16777619) >>> 0;
        }
    }

    return {
        kind: "image",
        width: WIDTH,
        height: HEIGHT,
        checksum: hash >>> 0,
        rgb: encodeBase64(bytes),
    };
}
`,
  },
  {
    id: 'ledger',
    name: 'Invoice index',
    kind: 'Data & memory',
    runs: 20,
    summary: 'Allocates 400 billing records per run, builds inverted Map/Set indices, evicts settled entries, and compacts.',
    source: `/* Data- and allocation-heavy subscription billing indexer: creates hundreds of
 * structured invoice records with nested line items and tag strings, deduplicates
 * idempotency keys in a Set, maintains multi-key inverted Maps, evicts settled
 * invoices mid-stream to force GC churn, and ranks top tenant balances. */

const REGIONS = ["us-east", "us-west", "eu-central", "ap-south"];
const PLANS = ["starter", "growth", "scale", "enterprise"];
const TAGS = ["annual", "metered", "overage", "credit", "promo", "renewal", "seat-add", "tax-exempt"];
const INVOICE_COUNT = 400;

function makeRandom(seed) {
    let state = seed >>> 0;
    return (limit) => {
        state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
        return state % limit;
    };
}

export function main() {
    const next = makeRandom(42);
    const seen = new Set();
    const byTenant = new Map();
    const byTag = new Map();
    const byBucket = new Map();
    const active = [];
    let evicted = 0;
    let duplicates = 0;

    for (let i = 0; i < INVOICE_COUNT; i++) {
        const tenantNum = next(160);
        const tenant = "tenant-" + tenantNum;
        const region = REGIONS[next(REGIONS.length)];
        const plan = PLANS[next(PLANS.length)];
        const idempotency = tenant + ":" + (i - (next(12) === 0 && i > 0 ? 1 : 0));

        if (seen.has(idempotency)) {
            duplicates += 1;
            continue;
        }
        seen.add(idempotency);

        const itemCount = next(4) + 1;
        const items = [];
        let subtotal = 0;
        for (let j = 0; j < itemCount; j++) {
            const qty = next(15) + 1;
            const unit = (next(45) + 5) * 100;
            const lineTotal = qty * unit;
            subtotal += lineTotal;
            items.push({
                sku: plan + "-m" + next(20),
                qty,
                unit,
                lineTotal,
            });
        }

        const tagA = TAGS[next(TAGS.length)];
        const tagB = TAGS[next(TAGS.length)];
        const tags = tagA === tagB ? [tagA] : [tagA, tagB];
        const settled = next(3) !== 0;

        const record = {
            id: "inv-" + i,
            tenant,
            region,
            plan,
            subtotal,
            settled,
            items,
            tags,
            meta: region + "/" + plan + "#" + itemCount,
        };
        active.push(record);

        let account = byTenant.get(tenant);
        if (account === undefined) {
            account = { tenant, total: 0, open: 0, count: 0, regions: new Set() };
            byTenant.set(tenant, account);
        }
        account.total += subtotal;
        if (!settled) account.open += subtotal;
        account.count += 1;
        account.regions.add(region);

        for (let t = 0; t < tags.length; t++) {
            const tag = tags[t];
            let list = byTag.get(tag);
            if (list === undefined) {
                list = [];
                byTag.set(tag, list);
            }
            list.push(record);
        }

        const bucketKey = region + ":" + plan;
        byBucket.set(bucketKey, (byBucket.get(bucketKey) || 0) + subtotal);

        // Periodic compaction: drop settled invoices to exercise allocation & GC churn.
        if (active.length > 110) {
            const kept = [];
            for (let k = 0; k < active.length; k++) {
                if (!active[k].settled) kept.push(active[k]);
                else evicted += 1;
            }
            active.length = 0;
            for (let k = 0; k < kept.length; k++) active.push(kept[k]);
        }
    }

    // Rank tenants by total revenue and compute a deterministic digest.
    const ranked = [];
    for (const account of byTenant.values()) {
        ranked.push({
            tenant: account.tenant,
            total: account.total,
            open: account.open,
            spread: account.regions.size,
        });
    }
    ranked.sort((a, b) => (b.total - a.total) || (a.tenant < b.tenant ? -1 : a.tenant > b.tenant ? 1 : 0));

    let tagPostings = 0;
    for (const list of byTag.values()) tagPostings += list.length;

    let bucketSum = 0;
    for (const amount of byBucket.values()) bucketSum += amount;

    let topScore = 0;
    for (let i = 0; i < 10 && i < ranked.length; i++) {
        topScore += ranked[i].total * (10 - i) + ranked[i].spread * 97;
    }

    return bucketSum + topScore + active.length * 101 + evicted * 37 + duplicates * 19 + tagPostings * 13;
}
`,
  },
];
