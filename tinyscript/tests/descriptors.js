function original() {}
export function main() {
  const descriptor = Object.getOwnPropertyDescriptor;
  const all = Object.getOwnPropertyDescriptors;
  const symbol = Symbol("field");
  const object = { [symbol]: 9, value: 7 };
  const copied = descriptor(object, "value");
  if (copied.value !== 7 || !copied.enumerable || !copied.writable || !copied.configurable) return 1;
  copied.value = 8;
  if (object.value !== 7 || descriptor(Object.create(object), "value") !== undefined) return 2;
  const snapshot = all(object);
  if (snapshot[symbol].value !== 9 || snapshot.value.value !== 7 || Reflect.ownKeys(snapshot)[1] !== symbol) return 3;
  const emoji = "😀";
  let found = descriptor(emoji, "0");
  if (found.value.charCodeAt(0) !== 55357 || found.writable || found.configurable || !found.enumerable) return 4;
  found = all(Object(emoji)).length;
  if (found.value !== 2 || found.writable || found.enumerable || found.configurable) return 5;
  const arr = [3,,7];
  arr[1000000] = 4;
  if (descriptor(arr, 1) !== undefined || descriptor(arr, 1000000).value !== 4) return 6;
  let length = Reflect.getOwnPropertyDescriptor(arr, "length");
  if (length.value !== 1000001 || !length.writable || length.configurable || length.enumerable) return 7;
  const math = all(Math);
  if (math.PI.value !== Math.PI || math.PI.writable || math.PI.enumerable || math.PI.configurable ||
      !math.max.writable || math.max.enumerable || !math.max.configurable || math.max.value !== Math.max) return 8;
  const tag = math[Symbol.toStringTag];
  if (tag.value !== "Math" || tag.writable || tag.enumerable || !tag.configurable) return 9;
  for (const name of ["Infinity","NaN","undefined"]) {
    const field = descriptor(globalThis,name);
    if (field.writable || field.configurable || field.enumerable) return 10;
  }
  const guest = all(original);
  if (guest.length.writable || guest.name.writable || !guest.name.configurable ||
      !guest.prototype.writable || guest.prototype.configurable || guest.prototype.enumerable) return 11;
  const native = all(Array);
  if (native.prototype.writable || native.prototype.configurable || native.name.writable || !native.name.configurable) return 12;
  const inherited = descriptor(Object.prototype, "__proto__");
  if (inherited.get.name !== "get __proto__" || inherited.set.name !== "set __proto__" ||
      inherited.enumerable || !inherited.configurable || Object.hasOwn(inherited, "value")) return 13;
  let child = {};
  if (Reflect.apply(inherited.get,child,[]) !== Object.prototype ||
      Reflect.apply(inherited.set,child,[object]) !== undefined || Object.getPrototypeOf(child) !== object) return 14;
  const re = /abc/i;
  const get = descriptor(RegExp.prototype,"source").get;
  if (Reflect.apply(get,re,[]) !== "abc" || descriptor(re,"source") !== undefined ||
      descriptor(re,"lastIndex").configurable || !descriptor(re,"lastIndex").writable) return 15;
  if (Reflect.get(RegExp.prototype,"source",re) !== Reflect.apply(get,re,[])) return 22;
  const foreign = [];
  Object.setPrototypeOf(foreign, RegExp.prototype);
  try { Reflect.apply(get,foreign,[]); return 23; } catch (e) { if (e.name !== "TypeError") return 24; }
  try { Reflect.get(RegExp.prototype,"source",foreign); return 25; } catch (e) { if (e.name !== "TypeError") return 26; }
  if (descriptor("x","2") !== undefined || descriptor(42, "anything") !== undefined) return 16;
  try { Reflect.getOwnPropertyDescriptor("x",0); return 17; } catch (e) { if (e.name !== "TypeError") return 18; }
  try { descriptor(null,"x"); return 19; } catch (e) { if (e.name !== "TypeError") return 20; }
  const proto = { ["__proto__"]: 33 };
  if (all(proto).__proto__.value !== 33 || Object.getPrototypeOf(all(proto)) !== Object.prototype) return 21;
  return 0;
}
