// Registry tokens (design §17, slice 8 D1): `defineRegistry`, shared by every plugin as a contract is (identity and
// types only), and what the defining plugin's facet serves it with (`compose`, `accepts`); the table `compose` gets and
// the composed value readers follow.
import { checkName } from "../contracts/names.js";
/** Declares a registry token: `name` and the `version` this plugin is built against. */
export function defineRegistry(name, options) {
    checkName(name, "registry");
    const { version } = options;
    // Declaration policy: JavaScript callers reach this check.
    if (!Number.isSafeInteger(version) || version < 1)
        throw new Error(`${name}.version: expected a positive integer`);
    return { kind: "registry", name, version };
}
//# sourceMappingURL=registry.js.map