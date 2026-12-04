class A {
  static = 4;
  readonly x: number = 5;
  public static readonly y: number = 6;
  ['z']: number = 7;
}
export function main() { const a = new A(); return a.static + a.x + A.y + a.z; }
