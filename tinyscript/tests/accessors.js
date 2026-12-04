function scalarWithArray() {
  const values = [,];
  const n = values[0];
  return Math.max(3, 4) + Number(n);
}
function read() { return this.value; }
function write(v) { this.value = v; return 1000; }
function fail() { throw new RangeError("access"); }
export function main() {
  const define = Object.defineProperty;
  const reflect = Reflect.defineProperty;
  const descriptor = Object.getOwnPropertyDescriptor;
  const base = {value: 1};
  const child = Object.create(base);
  child.value = 2;
  define(base,"x",{get:read,set:write,configurable:true,enumerable:true});
  if (base.x !== 1 || child.x !== 2 || Reflect.get(base,"x",child) !== 2) return 1;
  if ((child.x = 11) !== 11 || child.x !== 11 || base.value !== 1 || Object.hasOwn(child,"x")) return 2;
  if (!Reflect.set(base,"x",21,child) || child.value !== 21) return 3;
  const d = descriptor(base,"x");
  if (d.get !== read || d.set !== write || !d.enumerable || !d.configurable || Object.hasOwn(d,"value")) return 4;
  if (!reflect(base,"x",{configurable:false}) || !reflect(base,"x",{get:read,set:write}) ||
      reflect(base,"x",{get:fail}) || reflect(base,"x",{value:1})) return 5;
  define(child,"only",{get:fail});
  if (descriptor(child,"only").get !== fail || Reflect.set(child,"only",1)) return 6;
  try { const x = child.only; return 7; } catch (e) { if (e.name !== "RangeError") return 8; }
  try { child.only = 1; return 9; } catch (e) { if (e.name !== "TypeError") return 10; }
  const arr = [3];
  define(arr,0,{get:read,set:write});
  arr.value = 5;
  if (arr[0] !== 5 || (arr[0] = 8) !== 8 || arr.value !== 8) return 11;
  if (descriptor(arr,0).get !== read) return 12;
  define(child,"mute",{get:undefined,set:undefined,configurable:true});
  if (child.mute !== undefined || Reflect.set(child,"mute",0)) return 13;
  define(child,"mute",{value:9});
  if (child.mute !== 9 || descriptor(child,"mute").writable) return 14;
  let calls = 0;
  define(child,"fresh",{get:() => ++calls});
  if (child.fresh !== 1 || child.fresh !== 2 || calls !== 2) return 15;
  define(child,"effect",{get:function () {console.log("getter entered"); return this.value;}});
  if (child.effect !== 21) return 16;
  define(child,"effectful",{set:function (v) {console.log("setter entered"); this.effectValue = v;}});
  if ((child.effectful = 44) !== 44 || child.effectValue !== 44) return 17;
  const marker = {};
  define(child,"rethrow",{get:() => { throw marker; }});
  try { const ignored = Reflect.get(child,"rethrow"); return 18; } catch (e) { if(e !== marker) return 19; }
  define(Array.prototype, 0, {
    configurable: true, get: () => { Math.max = () => 40; return 2; }
  });
  if (scalarWithArray() !== 42) return 20;
  return 0;
}
