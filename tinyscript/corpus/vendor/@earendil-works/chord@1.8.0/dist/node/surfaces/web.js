// The web surface's server side (slice 11 §1, decisions "Slice 11's points" and "P3" to "P5"): the base bundle built
// from the app's entry after the server's start (`build`; the page and the surface's files wait for it, and answer 503
// when it failed; a change of a file it read asks for a restart, after which pages reload on the new base), the plugins'
// web scripts published as registered scripts and one combined file, `WebScripts` showing the current set (or that the
// build is under way), and the page through the app's own template; everything as `Http`
// contributions of the surface's facet, which the app puts among the server's core facets, or (`routes: false`) served
// by an app with an HTTP stack of its own through `file`, `pageAssets` and `base`. The app keeps its HTML,
// CSS, components and themes.
import { defineFacet } from "../../host/index.js";
import { REGISTER } from "../../surfaces/index.js";
import { Http } from "../http/index.js";
import { scriptsFacet } from "./current.js";
import { SurfaceBuild } from "./surface-build.js";
/** Where the web surface's files live. */
export const WEB_PREFIX = "/_chord/web/";
/**
 * The web surface: its facet (for the server's core facets) serves the page and the surface's files once `build` built
 * the base bundle (503 when it failed). The build is not started here; it runs in `context` until `close`: a
 * context that ends sooner (a request's) ends the build for good, which then answers 503 until a restart, so give it
 * the server's lifetime.
 */
export function webSurface(options, context) {
    const { kind = "web", entry, conditions, tsconfig, plugins } = options;
    const resolution = {
        ...(conditions === undefined ? {} : { conditions }),
        ...(tsconfig === undefined ? {} : { tsconfig }),
    };
    const building = new SurfaceBuild("browser", WEB_PREFIX, { kind, entry, resolution, plugins }, context);
    const facet = defineFacet((host, self) => {
        scriptsFacet("web", building).setup(host, self);
        if (options.routes === false)
            return;
        self.contribute(Http, {
            routes: webRoutes(options, building),
            csp: { "style-src": ["'self'"], "img-src": ["'self'", "data:"], "font-src": ["'self'"] },
            // Scripts from the surface's files only (and the page's nonce): no other same-origin response runs (Opus L8).
            scripts: [WEB_PREFIX],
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
        file: (path) => building.file(path),
        pageAssets: async () => {
            const parts = await building.parts();
            return parts === undefined ? undefined : pageAssets(parts.base, parts.published);
        },
        base: async () => (await building.parts())?.base.hash,
    };
}
/**
 * The surface's routes, each waiting for the build (503 when it failed): its files (served forever), its current base
 * hash (public), and the page.
 */
function webRoutes(options, building) {
    const access = options.public === true ? { public: true } : {};
    const serve = async (request) => building.file(request.path);
    const routes = {
        [`GET ${WEB_PREFIX}:file`]: { ...access, handler: serve },
        [`GET ${WEB_PREFIX}plugin/:file`]: { ...access, handler: serve },
        [`GET ${WEB_PREFIX}assets/:file`]: { ...access, handler: serve },
        // Asked by a page before it reconnects: another base means its code is outdated. Public: an outdated page whose
        // sign-in ended still learns it should reload.
        [`GET ${WEB_PREFIX}base`]: {
            public: true,
            handler: async () => {
                const parts = await building.parts();
                if (parts === undefined)
                    return { kind: "error", status: 503 };
                return { kind: "json", value: parts.base.hash, headers: { "Cache-Control": "no-store" } };
            },
        },
    };
    for (const path of options.paths ?? ["/"]) {
        routes[`GET ${path}`] = {
            ...access,
            page: true,
            handler: async (request) => {
                const parts = await building.parts();
                if (parts === undefined)
                    return { kind: "error", status: 503 };
                return { kind: "html", body: await options.page(request, pageAssets(parts.base, parts.published)) };
            },
        };
    }
    return routes;
}
/** What the page includes now: the bootstrap, the base script, the current combined file, the stylesheets. */
function pageAssets(base, published) {
    const { set } = published;
    const styles = [
        ...(base.style === undefined ? [] : [base.style]),
        ...set.plugins.flatMap(({ css }) => (css === undefined ? [] : [css])),
    ];
    return { bootstrap: pageBootstrap(base.hash, set), script: base.script, plugins: set.combined, styles };
}
/**
 * The page's inline bootstrap: the base hash and each plugin's stylesheet (`set`'s, the combined file's) for
 * `startPage`; how each stylesheet's load ended (`links`, by `href`: `load` or `error`, from a capturing listener the
 * page's start removes: a failed load still has a `sheet`, empty); and the `chordFacet` the combined file's scripts
 * call before the base bundle runs (they queue; `startPage` takes them). Also what a page built offline runs first
 * (a static page: `startPage({ follow: false })`).
 */
export function pageBootstrap(hash, set) {
    const styles = Object.fromEntries(set.plugins.flatMap(({ name, css }) => (css === undefined ? [] : [[name, css]])));
    // Inside a script element: no `<` (a `</script>` in a name would end it).
    const page = JSON.stringify({ base: hash, styles, links: {}, queued: [] }).replaceAll("<", "\\u003c");
    const watching = 'chordPage.watching=function(e){var t=e.target;if(t&&t.tagName==="LINK")chordPage.links[t.getAttribute("href")]=e.type};' +
        'document.addEventListener("load",chordPage.watching,true);document.addEventListener("error",chordPage.watching,true);';
    return `globalThis.chordPage=${page};${watching}globalThis.${REGISTER}=function(p,d,f){chordPage.queued.push([p,d,f])};`;
}
/** The page's tags for `assets`: the inline bootstrap with `nonce`, the stylesheets, then the deferred scripts. */
export function pageScripts(assets, nonce) {
    return [
        `<script nonce="${nonce}">${assets.bootstrap}</script>`,
        ...assets.styles.map((href) => `<link rel="stylesheet" href="${href}">`),
        `<script defer src="${assets.plugins}"></script>`,
        `<script defer src="${assets.script}"></script>`,
    ].join("\n");
}
//# sourceMappingURL=web.js.map