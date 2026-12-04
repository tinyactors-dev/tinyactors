// A payment library, as the checkout sample sees it: plain JavaScript that
// P_t never reads. `behaviour` lets the harness make it misbehave.
export const behaviour = { mutateCart: false, wrongReceipt: false };

export function charge(customer, amount) {
  if (behaviour.wrongReceipt) return { id: `r-${customer}`, amount: String(amount), approved: true };
  return { id: `r-${customer}`, amount, approved: true };
}

export function audit(cart) {
  // a library that annotates what it is given
  if (behaviour.mutateCart) cart.auditedAt = 1700000000;
  return true;
}

export function loadCart(json) {
  return JSON.parse(json);
}
