// FinalizationRegistry as real code uses it (Pi's pi-schema caches compiled schemas per object and
// registers each to drop its entry): construction, register, unregister by token, and the errors
// they throw. Cleanup callbacks never run here, which ECMA-262 allows (a host need not schedule
// cleanup jobs), so nothing below waits for one. Returns 0, or the number of the first check that
// failed.
export function main() {
  const dropped = [];
  const registry = new FinalizationRegistry((orderID) => dropped.push(orderID));
  const order = { id: "o1" }, payment = { id: "p1" }, token = {};
  if (registry.register(order, "o1") !== undefined || registry.register(payment, "p1", token) !== undefined) return 1;
  registry.register(order, "o1-again", token);
  if (registry.unregister(token) !== true || registry.unregister(token) !== false || registry.unregister({}) !== false) return 2;
  const symbolToken = Symbol("session");
  registry.register(order, 1, symbolToken);
  if (!registry.unregister(symbolToken) || dropped.length !== 0) return 3;
  if (Object.prototype.toString.call(registry) !== "[object FinalizationRegistry]" || FinalizationRegistry.length !== 1 ||
      FinalizationRegistry.prototype.register.length !== 2 || FinalizationRegistry.prototype.unregister.length !== 1 ||
      Object.getPrototypeOf(registry) !== FinalizationRegistry.prototype || typeof FinalizationRegistry !== "function") return 4;
  let thrown = "";
  try { FinalizationRegistry(() => {}); } catch (error) { thrown += error.name; }
  try { new FinalizationRegistry({}); } catch (error) { thrown += error.name; }
  try { registry.register(1, "held"); } catch (error) { thrown += error.name; }
  try { registry.register(order, order); } catch (error) { thrown += error.name; }
  try { registry.register(order, "held", 1); } catch (error) { thrown += error.name; }
  try { registry.register(Symbol.for("registered"), "held"); } catch (error) { thrown += error.name; }
  try { registry.unregister(1); } catch (error) { thrown += error.name; }
  try { FinalizationRegistry.prototype.register.call(new WeakMap(), order, 1); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeError".repeat(8)) return 5;
  // A subclass, and registry values kept in a Map, as caches keep them.
  class Cache extends FinalizationRegistry {
    constructor() { super(() => {}); this.entries = new Map(); }
    put(key, value) { this.entries.set(key.id, value); this.register(key, key.id, key); }
    drop(key) { this.entries.delete(key.id); return this.unregister(key); }
  }
  const cache = new Cache();
  cache.put(order, "compiled");
  if (!(cache instanceof FinalizationRegistry) || cache.entries.get("o1") !== "compiled" || !cache.drop(order) || cache.drop(order)) return 6;
  return 0;
}
