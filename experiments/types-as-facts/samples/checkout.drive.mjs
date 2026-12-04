// What the harness runs against checkout.ts. The payment library can be
// made to misbehave: change the cart it audits, or return a receipt whose
// amount is a string.
const cart = () => ({ customer: "c-1", currency: "EUR", lines: [{ sku: "tea", quantity: 2, price: 4.5 }] });

export const scenarios = (m, lib) => {
  const using = (behaviour, run) => () => {
    Object.assign(lib.behaviour, behaviour);
    try {
      return run();
    } finally {
      Object.assign(lib.behaviour, { mutateCart: false, wrongReceipt: false });
    }
  };
  return [
    ["checkout", using({}, () => m.checkout(cart()))],
    ["checkout, the library changes the cart", using({ mutateCart: true }, () => m.checkout(cart()))],
    ["checkout, the library returns a wrong receipt", using({ wrongReceipt: true }, () => m.checkout(cart()))],
    ["a cart from JSON, cast", () => m.fromJSON('{"customer":"c-2","currency":"USD","lines":[]}')],
    ["a cart from JSON in another order, cast", () => m.fromJSON('{"lines":[],"currency":"USD","customer":"c-2"}')],
    ["a cart from JSON, annotated", () => m.fromJSONChecked('{"customer":"c-2","currency":"USD","lines":[]}')],
    ["a cart from JSON in another order, annotated", () => m.fromJSONChecked('{"lines":[],"currency":"USD","customer":"c-2"}')],
    ["discount, untyped", () => m.discount({ total: 100, shipping: 5 }, 10)],
    ["a local cart", () => m.local()],
    ["a local cart, the library changes it", using({ mutateCart: true }, () => m.local())],
  ];
};
