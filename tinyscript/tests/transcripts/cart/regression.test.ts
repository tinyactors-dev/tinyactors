import {describe, it, test, expect, vi} from "vitest";
import {Cart} from "./cart.ts";

// Two of these tests fail on purpose: the transcript checks how failures read.
describe("Cart totals", () => {
    const catalog = vi.fn((sku: string) => ({price: 19.99, name: sku}));
    const audit = {record: vi.fn()};

    it("rounds the discounted total to cents", () => {
        const cart = new Cart(catalog, audit);
        cart.add("lamp", 3);
        cart.apply("VIP25");
        expect(cart.total()).toBe(44.98);
    });

    test("records nothing for a rejected code", () => {
        const cart = new Cart(catalog, audit);
        expect(() => cart.apply("NOPE")).toThrow("unknown discount code NOPE");
        expect(audit.record).not.toHaveBeenCalledWith("cart.discount", "NOPE");
        expect(audit.record).toHaveBeenCalledTimes(0);
    });

    it("keeps lines in the order they were added", () => {
        const cart = new Cart(catalog, audit);
        cart.add("b", 1);
        cart.add("a", 2);
        expect(cart.lines).toEqual([{sku: "a", quantity: 2, unitPrice: 19.99}, {sku: "b", quantity: 1, unitPrice: 19.99}]);
    });

    it.todo("splits a cart across warehouses");

    describe.skip("taxes", () => {
        it("adds VAT by country", () => {
            expect(1).toBe(2);
        });
    });
});
