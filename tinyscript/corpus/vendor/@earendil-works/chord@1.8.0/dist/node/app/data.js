// A host's data on its worker (decision "App kit naming and export"): the kit's object a running worker serves, through
// which the server exports the worker's data without stopping it. The worker packs its own open store (its export holds
// the commit queue while it reads: one consistent point) and its finished files into the archive at the path the server
// names. Only the server may ask (its principal); the worker's plugins never see it.
import { BACKGROUND_CONTEXT } from "../../context/index.js";
import { method, obj, remote, str } from "../../contracts/index.js";
import { forbidden } from "../../data/index.js";
import { samePrincipal } from "../../data/principal.js";
import { defineFacet } from "../../host/index.js";
import { packStore } from "./archive.js";
/**
 * The data of the worker at `address` (its JSON, as `addressParam` writes it): `exportTo` packs it at `path`, with the
 * server's part (its records and rows belonging to the address) from the JSONL file `server`.
 */
export const HostData = remote("chord.app.data", {
    version: 1,
    params: { address: str() },
    // The address a worker has: the server names it (`addressParam`); only its kind and params place the object.
    hostAddress: ({ address }) => JSON.parse(address),
    methods: { exportTo: method(obj({ path: str(), manifest: str(), server: str() })) },
});
/** `address` as `HostData`'s param. */
export function addressParam(address) {
    return JSON.stringify({ kind: address.kind, params: address.params, key: address.key });
}
/**
 * The kit's worker facet serving `HostData` for the worker's open `store` and its files directory `files`, to `server`
 * (the server's principal) only.
 */
export function hostDataFacet(store, files, server) {
    return defineFacet((host) => host.serve(HostData, (_params, principal) => {
        if (!samePrincipal(principal, server, BACKGROUND_CONTEXT)) {
            throw forbidden("chord.app.data: the server's only");
        }
        return {
            exportTo: async ({ path, manifest, server }, ctx) => {
                // The server's own manifest for this address.
                await packStore(store, files, JSON.parse(manifest), server, path, ctx);
                return null;
            },
        };
    }));
}
//# sourceMappingURL=data.js.map