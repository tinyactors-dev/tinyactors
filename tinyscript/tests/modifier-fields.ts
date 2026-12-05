// TypeScript fields named by a contextual modifier: the name is the key, not a modifier.
class Order {
  static = 1;
  readonly = 2;
  public = 3;
  override = 4;
  static static = 5;
  declare = 6;
  abstract = 7;
  accessor = 8;
  get = 9;
}
const o = new Order() as any;
export function main() { return [o.static, o.readonly, o.public, o.override, (Order as any).static, o.declare, o.abstract, o.accessor, o.get].join(); }
