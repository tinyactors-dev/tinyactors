// Step checks (ERNDL-1354, design §6 and §10 "Cached tables"): `tx.check((read) => …)` declares a check a transaction's
// commit runs in its commit step, before its writes, against the caches as adopted plus the overlay of its group's
// earlier steps. A check is synchronous (a promise is a type error, and refused from untyped code); any throw refuses
// the commit with that error; nothing else of the commit is written. So a permission and the write it permits are one
// decision, with no queue of the plugin's own.
import { invalid } from "../data/internal.js";
import { NO_ITEMS } from "../lists.js";
/** What a check's `read` takes: something that gives its view through a step's group (a cache, a read handle). */
export const VIEW_AT = Symbol("chord.cache.viewAt");
/**
 * Stages `check` in the commit's first phase (before its writes): it runs with a `read` of the step, valid only while
 * it runs. A throw, or a promise returned (refused `invalid/args`, the promise's own outcome ignored), calls `refused`
 * with the error and refuses the commit with it.
 */
export function stageCheck(check, refused) {
    return {
        order: "check",
        apply: async (step) => {
            const scope = { open: true };
            const read = (cache) => {
                if (!scope.open)
                    throw invalid("args", "a step check's read used after its check");
                return cache[VIEW_AT](step.executor, scope);
            };
            try {
                // Plugin code reads through `read`; what it passes is a cache or a read handle (the types say so).
                const result = check(read);
                // Plugin code bundled without type checks may return a promise: its reads would come after the step.
                if (isThenable(result)) {
                    result.then(undefined, () => { });
                    throw invalid("args", "a step check is synchronous: it returned a promise");
                }
            }
            catch (error) {
                refused(error);
                throw error;
            }
            finally {
                scope.open = false;
            }
            return NO_ITEMS;
        },
    };
}
/** Whether `value` (a check's result, plugin code: a trust boundary) is a promise-like. */
function isThenable(value) {
    return ((typeof value === "object" || typeof value === "function") &&
        value !== null &&
        typeof value.then === "function");
}
//# sourceMappingURL=cache-check.js.map