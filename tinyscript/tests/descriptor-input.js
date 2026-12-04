export function main() {
  const define = Object.defineProperty;
  const target = {};
  const descriptor = {};
  const order = [];
  define(descriptor, "enumerable", {get: function() {
      order.push(1);
      define(this, "writable", {get: () => {order.push(4); return true;}});
      return 1;
  }});
  define(descriptor, "configurable", {get: () => {order.push(2); return false;}});
  define(descriptor, "value", {get: () => {order.push(3); console.log("reading descriptor"); return 41;}});
  if (!Reflect.defineProperty(target,"v",descriptor)) return 1;
  const d = Object.getOwnPropertyDescriptor(target,"v");
  if (d.value !== 41 || !d.enumerable || !d.writable || d.configurable) return 2;
  if (order.length !== 4 || order[0] !== 1 || order[1] !== 2 || order[2] !== 3 || order[3] !== 4) return 3;
  const invalid = {};
  let reached = false;
  define(invalid,"get",{get: () => 1});
  define(invalid,"set",{get: () => {reached = true; return undefined;}});
  try { define(target,"invalid",invalid); return 4; } catch(e) { if(e.name !== "TypeError") return 5; }
  if (reached || Object.hasOwn(target,"invalid")) return 6;
  const marker = {};
  const throwing = {};
  define(throwing,"value",{get:() => {throw marker;}});
  try { define(target,"threw",throwing); return 7; } catch(e) { if(e !== marker) return 8; }
  if (Object.hasOwn(target,"threw")) return 9;
  return 0;
}
