import {describe, it, expect, vi, beforeEach} from "vitest";
import {Cart} from "./cart.ts";

const products: Record<string, {price: number, name: string}> = {
    "tea-500": {price: 12.5, name: "Green tea, 500 g"},
    "mug-white": {price: 9, name: "White mug"},
};

describe("Cart", () => {
    let catalog = vi.fn((sku: string) => products[sku]);
    const audit = {record: (event: string, detail: unknown) => {}};
    let cart = new Cart(catalog, audit);

    beforeEach(() => {
        catalog = vi.fn((sku: string) => products[sku]);
        cart = new Cart(catalog, audit);
    });

    it("adds a line priced from the catalog", () => {
        const line = cart.add("tea-500", 2);
        expect(line).toEqual({sku: "tea-500", quantity: 2, unitPrice: 12.5});
        expect(catalog).toHaveBeenCalledWith("tea-500");
        expect(catalog).toHaveBeenCalledTimes(1);
        expect(cart.lines).toHaveLength(1);
    });

    it("merges a second add of the same sku", () => {
        cart.add("mug-white", 1);
        cart.add("mug-white", 3);
        expect(cart.lines).toMatchObject([{sku: "mug-white", quantity: 4}]);
        expect(cart.subtotal()).toBe(36);
    });

    it("refuses unknown skus and quantities that are not positive", () => {
        expect(() => cart.add("kettle", 1)).toThrow("unknown sku kettle");
        expect(() => cart.add("tea-500", 0)).toThrow(RangeError);
        expect(() => cart.add("tea-500", 1)).not.toThrow();
        expect(cart.lines.map((line) => line.sku)).toContain("tea-500");
    });

    it("applies a discount code and records it", () => {
        const record = vi.spyOn(audit, "record");
        cart.add("tea-500", 4);
        cart.apply("WELCOME10");
        expect(cart.total()).toBe(45);
        expect(record).toHaveBeenCalledWith("cart.discount", "WELCOME10");
        expect(record).toHaveBeenCalledWith("cart.add", {sku: "tea-500", quantity: 4});
        expect(() => cart.apply("FREE")).toThrow(/unknown discount/);
        record.mockRestore();
        expect(vi.isMockFunction(audit.record)).toBeFalsy();
    });

    it("answers from a mocked catalog", () => {
        const fake = vi.fn().mockReturnValueOnce({price: 1, name: "sample"}).mockReturnValue(undefined);
        const sampler = new Cart(fake, audit);
        expect(sampler.add("sample", 1).unitPrice).toBe(1);
        expect(() => sampler.add("sample-2", 1)).toThrow();
        expect(fake.mock.calls).toStrictEqual([["sample"], ["sample-2"]]);
        expect(fake).not.toHaveBeenCalledWith("tea-500");
        expect(sampler.discount).toBeFalsy();
        expect(products["kettle"]).toBeUndefined();
        expect(products["tea-500"]).toBeDefined();
        expect(sampler.lines[0]).not.toBeNull();
        expect(sampler.lines.length).toBeTruthy();
    });
});
