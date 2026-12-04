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
  const array = [1,2,3,4,5];
  if (!reflect(array,2,{configurable:false, writable:false})) return 26;
  if (!describe(array,2).enumerable || describe(array,2).writable || array[2] !== 3) return 27;
  if (reflect(array,"length",{value:1,writable:false}) || array.length !== 3 ||
      Object.hasOwn(array,3) || Object.hasOwn(array,4) || describe(array,"length").writable) return 28;
  if (reflect(array,3,{value:9}) || !reflect(array,"length",{value:"3"}) ||
      reflect(array,"length",{value:2}) || reflect(array,"length",{writable:true})) return 29;
  try { array[2] = 8; return 30; } catch (e) { if (e.name !== "TypeError") return 31; }
  try { array.push(4); return 32; } catch (e) { if (e.name !== "TypeError") return 33; }
  try { array.pop(); return 34; } catch (e) { if (e.name !== "TypeError") return 35; }
  try { reflect(array,"length",{value:3.5}); return 36; } catch (e) { if (e.name !== "RangeError") return 37; }
  const sparse = [];
  if (!reflect(sparse,1000000000,{value:3,configurable:true}) || sparse.length !== 1000000001) return 38;
  if (!reflect(sparse,"length",{value:"1"}) || sparse.length !== 1 || Object.hasOwn(sparse,1000000000)) return 39;
  const last = ["a","b"];
  define(last,"length",{writable:false});
  try { last.pop(); return 40; } catch (e) { if (e.name !== "TypeError") return 41; }
  if (last.length !== 2 || Object.hasOwn(last,1)) return 42;
  if (!reflect(last,1,{value:"b"}) || reflect(last,2,{value:"c"})) return 43;
  const parent = {};
  define(parent,1,{value:"inherited"});
  const child = [];
  Object.setPrototypeOf(child,parent);
  try {child[1] = "own"; return 44;} catch(e) { if (e.name !== "TypeError") return 45; }
  if (Object.hasOwn(child,1) || child[1] !== "inherited") return 46;
  return 0;
}
