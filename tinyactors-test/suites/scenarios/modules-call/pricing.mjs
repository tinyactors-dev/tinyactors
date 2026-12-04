// A price is a positive number.
export function valid(price) {
  return typeof price === 'number' && price > 0;
}
