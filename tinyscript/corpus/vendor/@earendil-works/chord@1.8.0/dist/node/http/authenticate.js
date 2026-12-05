// Who someone is (decision "The HTTP server is a native object", replacing the `authenticate` option): the registry
// `Authenticators`, one function per contributor, asked in contributor order (plugin name: an order with no meaning, so
// an app needing precedence between credentials contributes one authenticator that decides); the first principal
// returned wins, a throwing one is reported and skipped.
import { defineRegistry } from "../../registries/index.js";
/** The registry of authenticators (served by `http.facet`). */
export const Authenticators = defineRegistry("chord.http.authenticators", {
    version: 1,
});
/** Composes `Authenticators`: every contribution in contributor order. */
export function composeAuthenticators(table) {
    return table.map(({ plugin, value }) => ({ plugin, authenticate: value }));
}
/**
 * The principal of `request`: the first one an authenticator returns, in order; one that throws is reported through
 * `failed` and skipped; none: `undefined` (anonymous). Once `context` is aborted no further authenticator starts.
 */
export async function authenticate(authenticators, request, failed, context) {
    for (const { plugin, authenticate } of authenticators) {
        // A request gone or sealed starts no new work (Sol's second recheck C).
        if (context.abortSignal?.aborted)
            return undefined;
        try {
            const principal = await authenticate(request, context);
            if (principal !== undefined)
                return principal;
        }
        catch (error) {
            failed(plugin, error);
        }
    }
    return undefined;
}
//# sourceMappingURL=authenticate.js.map