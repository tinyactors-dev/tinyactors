// A pricing module that keeps state of its own between calls (a module-level
// counter, as a cache or a rate limiter would): a replay in the same process
// computes another total, so its runs cannot be replayed.
let calls = 0;
export const modules = {
  pricing: {
    total(items) { calls += 1; return items.reduce((sum, item) => sum + item.price * item.quantity, 0) + calls; },
  },
};
