/**
 * @tinyactors/scxmljs/view — the `<scxml-view>` custom element: a whole
 * statechart, drawn and running, with no JavaScript of your own.
 *
 * ```html
 * <script type="module">import "@tinyactors/scxmljs/view";</script>
 * <scxml-view src="traffic-light.scxml"></scxml-view>
 * ```
 *
 * Importing this module registers `<scxml-view>`. The data model engine is
 * loaded on demand: the QuickJS sandbox by default, the host's engine with
 * the `trusted` attribute, and neither when you set the `session` property
 * to a session of your own.
 *
 * The layout is exported too (`layoutChart`, `autoCollapse`), for hosts that
 * draw charts themselves.
 *
 * @packageDocumentation
 */
export { sourceDescription } from "./view/describe.js";
export { ScxmlView, ViewSourceError, } from "./view/element.js";
export { autoCollapse, layoutChart, PORTAL_BORDERS, portalTransitions, } from "./view/layout.js";
export { defaultViewStrings } from "./view/strings.js";
//# sourceMappingURL=view.js.map