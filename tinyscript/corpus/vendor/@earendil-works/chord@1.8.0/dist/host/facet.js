// Facets (§16): a plugin's setup for one host, typed by the app's principal type. A setup only declares: the types and
// registries it serves, its contributions to registries (slice 8), the host's presence lists and principal keys; it
// has no documents, routines or natives, so a facet cannot fail after `load`.
/** Defines a facet; base code binds `P` once, next to its principal type. */
export function defineFacet(setup) {
    return { setup };
}
/**
 * Runs a facet's setup and returns the types and registries it served and its contributions, in order; `host` gives
 * the host's presence lists and principal keys.
 */
export function setUp(name, facet, host) {
    const served = [];
    const contributions = [];
    let open = true;
    const assertOpen = (what) => {
        if (!open)
            throw new Error(`${name}: ${what} is valid only in the facet's setup`);
    };
    const facetHost = {
        serve: (Type, implementation, options = {}) => {
            assertOpen("host.serve");
            // Served types and registries are dispatched by their kind; a factory matches its own contract, a provider
            // its own registry.
            if (Type.kind === "registry") {
                served.push({
                    kind: "registry",
                    registry: Type,
                    provider: implementation,
                });
            }
            else {
                served.push({ kind: "type", contract: Type, factory: implementation, options });
            }
        },
        references: host.references,
        principalKey: host.principalKey,
    };
    const self = {
        contribute: (registry, value) => {
            assertOpen("self.contribute");
            if (contributions.some((each) => each.registry.name === registry.name)) {
                throw new Error(`${name}: registry ${registry.name} is contributed to twice`);
            }
            contributions.push({ registry: registry, value });
        },
    };
    try {
        facet.setup(facetHost, self);
    }
    finally {
        open = false;
    }
    return { served, contributions };
}
//# sourceMappingURL=facet.js.map