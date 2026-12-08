type Dollars = number;

function shippingQuote(tier: number, weight: number, express: boolean): Dollars {
    let baseRate: Dollars;
    if (tier === 2) {
        baseRate = 0;
    } else if (tier === 1) {
        baseRate = 1.5;
    } else {
        baseRate = 3.25;
    }
    let priority: boolean;
    if (express) {
        priority = weight <= 8;
    } else {
        priority = false;
    }
    let fee: number;
    if (priority) {
        fee = baseRate * weight + 12;
    } else {
        fee = baseRate * weight + 4;
    }
    return fee;
}

export function main(): number {
    let total: number = 0;
    for (let i: number = 0; i < 10000; i++) {
        total += shippingQuote(i % 3, (i % 10) + 1, (i & 1) === 0);
    }
    return Math.round(total * 100);
}
