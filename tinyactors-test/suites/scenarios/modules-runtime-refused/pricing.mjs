// A portable module: QuickJS's, never a runtime datamodel's.
export function valid(price) {
  return typeof price === 'number' && price > 0;
}
