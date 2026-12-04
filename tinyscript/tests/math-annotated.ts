export function magnitude(input: number): number {
  return Math.abs(input);
}

export function main() {
  if (magnitude(-8) !== 8) return 1;
  Math.abs = () => "guest value";
  if (magnitude(-8) !== "guest value") return 2;
  return 0;
}
