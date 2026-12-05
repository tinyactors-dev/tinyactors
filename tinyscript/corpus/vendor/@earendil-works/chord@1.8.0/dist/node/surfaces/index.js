// Chord v2's client surfaces, the server side (`@earendil-works/chord/surfaces`; slice 11 §1, §4): the web surface
// (base bundle, plugin scripts, `WebScripts`, the page) and the terminal surface; the scan of a Node entry's base code
// in the same base child (`nodeBaseInputs`, `editedSince`: the app kit's record of the server's own code).
export { buildBase, processConditions } from "./bundle.js";
export { editedSince, nodeBaseInputs } from "./node-base.js";
export { TUI_PREFIX, tuiSurface } from "./tui.js";
export { pageBootstrap, pageScripts, WEB_PREFIX, webSurface, } from "./web.js";
//# sourceMappingURL=index.js.map