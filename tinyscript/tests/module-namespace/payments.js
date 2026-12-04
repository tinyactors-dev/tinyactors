// Evaluated before refunds.js finishes: its namespace's bindings are still uninitialized.
import * as refunds from "./refunds.js";
export let read = "none";
try { refunds.limit; } catch (error) { read = error.constructor.name; }
export let keys = "none";
try { Object.keys(refunds); } catch (error) { keys = error.constructor.name; }
export const names = Object.getOwnPropertyNames(refunds).join(",");
export const has = "limit" in refunds;
export let sealed = "none";
try { Object.isSealed(refunds); } catch (error) { sealed = error.constructor.name; }
export let own = "none";
try { Object.hasOwn(refunds, "limit"); } catch (error) { own = error.constructor.name; }
export let descriptor = "none";
try { Object.getOwnPropertyDescriptor(refunds, "limit"); } catch (error) { descriptor = error.constructor.name; }
export let spread = "none";
try { ({ ...refunds }); } catch (error) { spread = error.constructor.name; }
export let defined = "none";
try { Reflect.defineProperty(refunds, "limit", {}); } catch (error) { defined = error.constructor.name; }
export let received = "none";
try { Reflect.set({}, "limit", 1, refunds); } catch (error) { received = error.constructor.name; }
