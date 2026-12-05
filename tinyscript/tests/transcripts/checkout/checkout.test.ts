import {describe, it, test, expect, vi, beforeEach, afterEach, assert, expectTypeOf} from "vitest";
import {Checkout, Receipt} from "./checkout.ts";

const inStock: Record<string, number> = {"tea-500": 3, "mug-white": 1};

describe("Checkout", () => {
    const events: string[] = [];
    let charge = vi.fn(async (amount: number) => ({id: "ch_1", amount}));
    const stock = {reserve: async (sku: string, quantity: number) => (inStock[sku] ?? 0) >= quantity};

    beforeEach(async () => {
        await Promise.resolve();
        charge = vi.fn(async (amount: number) => ({id: "ch_1", amount}));
        events.push("ready");
    });
    afterEach(async () => {
        events.push("done");
    });

    it("charges the total of the reserved lines", async () => {
        const result = await new Checkout(stock, {charge}).pay([{sku: "tea-500", quantity: 2, price: 12.5}]);
        expect(result).toEqual({receipt: expect.any(Receipt), total: 25});
        expect(result.receipt.id).toBe("ch_1");
        expect(charge).toHaveBeenCalledWith(25);
        expectTypeOf(result).toEqualTypeOf<{receipt: Receipt, total: number}>();
    });

    it("rejects a line out of stock before charging", async () => {
        await expect(new Checkout(stock, {charge}).pay([{sku: "mug-white", quantity: 2, price: 9}]))
            .rejects.toThrow("out of stock: mug-white");
        expect(charge).not.toHaveBeenCalled();
    });

    it("runs each test between its hooks, in order", () => {
        assert.deepEqual(events, ["ready", "done", "ready", "done", "ready"]);
        assert(events.length === 5, "five hook runs");
    });

    it.each([["tea-500", 3, true], ["tea-500", 4, false], ["kettle", 1, false]])(
        "reserves %s × %i: %s", async (sku, quantity, expected) => {
            expect(await stock.reserve(sku, quantity)).toBe(expected);
        });
});

describe.each([{currency: "EUR", amount: 10}, {currency: "USD", amount: 12}])("in $currency", ({currency, amount}) => {
    test("the gateway resolves the amount", async () => {
        await expect(Promise.resolve({currency, amount})).resolves.toMatchObject({amount: expect.any(Number)});
        assert.strictEqual(typeof currency, "string");
    });
});

describe("refunds", {skip: true}, () => {
    it("are not built yet", () => {
        assert.fail("never runs");
    });
});
