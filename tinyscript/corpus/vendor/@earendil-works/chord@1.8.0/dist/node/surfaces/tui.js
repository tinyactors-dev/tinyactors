// The terminal surface's server side (slice 11 §4, decisions "Slice 11, P3" and "P8"): the terminal kind's base bundle
// (one ES module the sandbox evaluates) built from the app's terminal entry after the server's start (`build`; the
// launcher's start and the surface's files wait for it, and answer 503 when it failed; a change of a file it read asks
// for a restart, after which a terminal starts a new sandbox on the new base), the kind's plugin scripts published as
// registered scripts and one combined file, `TuiScripts` showing the current set, all served to the
// launcher, which signs in with a token. Routes and objects are `Http` contributions of the surface's facet.
import { defineFacet } from "../../host/index.js";
import { Http } from "../http/index.js";
import { scriptsFacet } from "./current.js";
import { SurfaceBuild } from "./surface-build.js";
/** Where the terminal surface's files live. */
export const TUI_PREFIX = "/_chord/tui/";
/**
 * The terminal surface: its facet (for the server's core facets) serves the launcher's start and the surface's files
 * once `build` built the base bundle (503 when it failed). The build is not started here; it runs in `context` until
 * `close`: a context that ends sooner (a request's) ends the build for good, which then answers 503 until a restart,
 * so give it the server's lifetime.
 */
export function tuiSurface(options, context) {
    const { kind = "tui", entry, conditions, tsconfig, plugins } = options;
    const resolution = {
        ...(conditions === undefined ? {} : { conditions }),
        ...(tsconfig === undefined ? {} : { tsconfig }),
    };
    const building = new SurfaceBuild("sandbox", TUI_PREFIX, { kind, entry, resolution, plugins }, context);
    const serve = async (request) => building.file(request.path);
    const facet = defineFacet((host, self) => {
        scriptsFacet("tui", building).setup(host, self);
        self.contribute(Http, {
            routes: {
                [`GET ${TUI_PREFIX}start`]: async () => {
                    const parts = await building.parts();
                    if (parts === undefined)
                        return { kind: "error", status: 503 };
                    const { base, published } = parts;
                    const start = { base: base.hash, script: base.script, combined: published.set.combined };
                    return { kind: "json", value: start, headers: { "Cache-Control": "no-store" } };
                },
                [`GET ${TUI_PREFIX}base`]: {
                    public: true,
                    handler: async () => {
                        const parts = await building.parts();
                        if (parts === undefined)
                            return { kind: "error", status: 503 };
                        return { kind: "json", value: parts.base.hash, headers: { "Cache-Control": "no-store" } };
                    },
                },
                [`GET ${TUI_PREFIX}:file`]: serve,
                [`GET ${TUI_PREFIX}plugin/:file`]: serve,
            },
        });
    });
    return {
        facet,
        step: (name) => building.step(name),
        build: () => building.build(),
        get built() {
            return building.built;
        },
        close: () => building.close(),
    };
}
//# sourceMappingURL=tui.js.map