// Checkout: values from a library meet local annotations, a foreign call
// that may change what it was given, a cast, and an entry without types.

import { audit, charge, loadCart } from "./lib/payments.mjs";

export type CartLine = { sku: string; quantity: number; price: number };
export type Cart = { customer: string; currency: "EUR" | "USD"; lines: CartLine[] };
export type Receipt = { id: string; amount: number; approved: boolean };

export function cartTotal(cart: Cart): number {
  let total = 0;
  for (const line of cart.lines) total += line.quantity * line.price;
  return total;
}

export function checkout(cart: Cart): string {
  const before = cart.customer;
  audit(cart);
  const after = cart.customer;
  const receipt: Receipt = charge(cart.customer, cartTotal(cart));
  if (!receipt.approved) return `declined for ${before}`;
  return `${after}: ${receipt.id} ${receipt.amount.toFixed(2)} ${cart.currency}`;
}

export function fromJSON(json: string): number {
  const cart = loadCart(json) as Cart;
  return cart.lines.length + cart.customer.length;
}

export function fromJSONChecked(json: string): number {
  const cart: Cart = loadCart(json);
  return cart.lines.length + cart.customer.length;
}

export function discount(cart, percent) {
  return cart.total * (1 - percent / 100) + cart.shipping;
}

export function local(): number {
  const cart = { customer: "c-7", currency: "EUR" as const, lines: [{ sku: "tea", quantity: 3, price: 4 }] };
  const total = cartTotal(cart);
  audit(cart);
  return total + cart.lines.length;
}
