// An order book whose namespace the tests read: live bindings, a function, a default.
export let placed = 0;
export const currency = "EUR";
export function place() { placed++; return placed; }
export default "order-book";
export { placed as count };
