// Revocation keys (§4, R10, R11): what `revokedBy` says revokes a principal, as canonical JSON, computed once per
// principal object.
import { canonicalJson } from "../data/internal.js";
/** A host's revocation keys: each principal's, cached weakly by the principal object. */
export class RevocationKeys {
    #revokedBy;
    #keys = new WeakMap();
    constructor(revokedBy) {
        this.#revokedBy = revokedBy;
    }
    /**
     * Whether `key` (a revocation's canonical JSON) is one of `principal`'s revocation keys: the canonical JSON of each
     * value `revokedBy` returns for it, computed on its first use.
     */
    revokes(principal, key, context) {
        const revokedBy = this.#revokedBy;
        if (revokedBy === undefined)
            return false;
        let keys = this.#keys.get(principal);
        if (keys === undefined) {
            keys = new Set(revokedBy(principal).map((revocation) => canonicalJson(revocation, context)));
            this.#keys.set(principal, keys);
        }
        return keys.has(key);
    }
}
//# sourceMappingURL=revocation.js.map