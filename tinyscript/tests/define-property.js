function guest(value) { return value; }

export function main() {
  const define = Object.defineProperty;
  const reflect = Reflect.defineProperty;
  const describe = Object.getOwnPropertyDescriptor;
  const object = {a:1, b:2, c:3, d:4, e:5, f:6, g:7, h:8};
  if (define(object, "g", {enumerable:false, writable:false}) !== object) return 1;
  if (object.g !== 7 || object.h !== 8 || Object.keys(object).length !== 7 || Object.keys(object)[6] !== "h") return 2;
  try { object.g = 99; return 3; } catch (e) { if (e.name !== "TypeError") return 4; }
  if (!reflect(object, "g", {value:9, writable:true}) || object.g !== 9) return 5;
  object.g = 10;
  if (object.g !== 10 || describe(object,"g").enumerable) return 6;
  if (!reflect(object,"fixed",{value:NaN}) || !reflect(object,"fixed",{value:NaN})) return 7;
  if (reflect(object,"fixed",{value:1}) || reflect(object,"fixed",{writable:true}) ||
      reflect(object,"fixed",{enumerable:true}) || reflect(object,"fixed",{configurable:true})) return 8;
  try { define(object,"fixed",{value:2}); return 9; } catch (e) { if (e.name !== "TypeError") return 10; }
  define(object,"zero",{value:-0});
  if (reflect(object,"zero",{value:0}) || !reflect(object,"zero",{value:-0})) return 11;
  const symbol = Symbol("key");
  const desc = Object.create({writable:1, enumerable:"yes", value:3});
  if (!reflect(object,symbol,desc) || !describe(object,symbol).enumerable || object[symbol] !== 3) return 12;
  if (!reflect(object,symbol,{writable:false}) || reflect(object,symbol,{writable:true})) return 13;
  const proto = Object.getPrototypeOf(object);
  define(object,"__proto__",{value:12});
  if (object.__proto__ !== 12 || Object.getPrototypeOf(object) !== proto) return 14;
  try { define(object,"x",{get:3}); return 15; } catch (e) { if (e.name !== "TypeError") return 16; }
  try { reflect(object,"x",{value:3,set:undefined}); return 17; } catch (e) { if (e.name !== "TypeError") return 18; }
  if (Object.hasOwn(object,"x")) return 19;
  Object.preventExtensions(object);
  if (reflect(object,"missing",{}) || !reflect(object,"h",{value:88}) || object.h !== 88) return 20;
  const s = Object("xy");
  if (!reflect(s,1,{value:"y"}) || reflect(s,1,{value:"x"}) || reflect(s,"length",{value:0})) return 21;
  define(guest,"name",{value:"renamed",writable:true});
  if (guest.name !== "renamed") return 22;
  guest.name = "again";
  if (guest.name !== "again") return 23;
  if (reflect(Math,"PI",{value:0}) || !reflect(Math,"PI",{value:Math.PI})) return 24;
  if (reflect(globalThis,"Infinity",{enumerable:true})) return 25;
  return 0;
}
