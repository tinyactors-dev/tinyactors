// Iterator.prototype.take and drop with a limit that is an object, as a paged feed of orders does: the
// page size converts through its valueOf before the feed's next is read, and a conversion that
// throws, or a limit out of range, closes the feed.
// Returns 0, or the number of the first check that failed.
function feed(values, log) {
  let index = 0;
  return {
    get next() { log.push("next"); return () => index < values.length ? { value: values[index++], done: false } : { value: undefined, done: true }; },
    return() { log.push("return"); return {}; },
  };
}

export function main() {
  const log = [];
  const size = { valueOf() { log.push("size"); return 2; } };
  const page = Iterator.prototype.take.call(feed(["a1", "b2", "c3"], log), size);
  if (log.join() !== "size,next" || page.toArray().join() !== "a1,b2") return 1;

  const skip = { valueOf() { return 1.9; } };
  if (Iterator.prototype.drop.call(feed(["a1", "b2", "c3"], []), skip).toArray().join() !== "b2,c3") return 2;

  // A throwing conversion closes the feed and is thrown; next is never read.
  const closed = [];
  let failed;
  try { Iterator.prototype.take.call(feed([], closed), { valueOf() { throw new SyntaxError("bad size"); } }); } catch (error) { failed = error.name; }
  if (failed !== "SyntaxError" || closed.join() !== "return") return 3;

  // NaN, a negative limit, and one past 2^53 - 1 are RangeErrors that close the feed.
  const limits = [{ valueOf() { return NaN; } }, { valueOf() { return -1; } }, { valueOf() { return 2 ** 53; } }];
  for (let i = 0; i < limits.length; i++) {
    const seen = [];
    failed = "";
    try { Iterator.prototype.drop.call(feed([], seen), limits[i]); } catch (error) { failed = error.name; }
    if (failed !== "RangeError" || seen.join() !== "return") return 4 + i;
  }
  return 0;
}
