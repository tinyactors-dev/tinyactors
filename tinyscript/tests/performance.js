// performance.now() and performance.timeOrigin (High Resolution Time), read through the clock effect as Date.now.
const before = Date.now();
const now = performance.now();
const after = Date.now();
const read = performance.now;
const later = read.call(performance);
let unbound = "";
try { read(); } catch (e) { unbound = e.name; }
let other = "";
try { read.call({}); } catch (e) { other = e.name; }
const origin = performance.timeOrigin;
console.log(typeof now, origin + now >= before - 1 && origin + now <= after + 1, later >= now, unbound, other,
  typeof performance, Object.prototype.toString.call(performance), read.name, read.length, Object.keys(performance).length,
  "timeOrigin" in performance, typeof origin);
