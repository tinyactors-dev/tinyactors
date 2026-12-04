export let placed = 0;
export function place() { placed++; return placed; }
export default function receipt(n) { return "receipt " + n; }
export const currency = "EUR";
