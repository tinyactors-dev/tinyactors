export function main() {
  const define = Object.defineProperty;
  const symbol = Symbol("last");
  const source = {first:0, later:0, removed:1};
  let reads = 0;
  define(source,"later",{enumerable:false});
  define(source,"first",{get:function() {
    ++reads;
    define(this,"later",{value:2,enumerable:true});
    delete this.removed;
    this.newKey = 9;
    console.log("read first");
    return 1;
  }});
  define(source,symbol,{enumerable:true,get:() => 3});
  const values = Object.values(source);
  if (reads !== 1 || values.length !== 2 || values[0] !== 1 || values[1] !== 2) return 1;
  const pairs = Object.entries(source);
  if (reads !== 2 || pairs.length !== 3 || pairs[0][0] !== "first" || pairs[0][1] !== 1 ||
      pairs[1][0] !== "later" || pairs[1][1] !== 2 || pairs[2][0] !== "newKey") return 2;
  const result = {...source};
  if (reads !== 3 || result.first !== 1 || result.later !== 2 || result[symbol] !== 3 ||
      Object.hasOwn(result,"removed") || result.newKey !== 9) return 3;
  const d = Object.getOwnPropertyDescriptor(result,"first");
  if (d.value !== 1 || !d.writable || !d.enumerable || !d.configurable || Object.hasOwn(d,"get")) return 4;
  const parent = {};
  define(parent,"hidden",{set:() => {throw 8;}});
  const copied = {__proto__:parent, ...{hidden:42}};
  if (copied.hidden !== 42) return 5;
  const marker = {};
  const throwing = {};
  define(throwing,"1",{get:()=>{throw marker;},enumerable:true});
  try { Object.values(throwing); return 6; } catch(e) { if(e !== marker) return 7; }
  try { const copy = {...throwing}; return 8; } catch(e) { if(e !== marker) return 9; }
  const arr = [42,,2];
  define(arr,0,{get:function() {delete this[2];this[1] = 3;return 5;}});
  const arrayValues = Object.values(arr);
  if (arrayValues.length !== 1 || arrayValues[0] !== 5) return 10;
  try { Object.entries(null); return 11; } catch(e) {if(e.name !== "TypeError") return 12;}
  try { Object.keys(null); return 13; } catch(e) {if(e.name !== "TypeError") return 14;}
  try { Object.values(undefined); return 15; } catch(e) {if(e.name !== "TypeError") return 16;}
  return 0;
}
