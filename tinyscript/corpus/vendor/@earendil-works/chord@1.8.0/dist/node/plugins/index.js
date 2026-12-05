// Chord v2's plugins component (`@earendil-works/chord/plugins`; slices 7c, 12): plugin directories and single-file
// plugins found, built into scripts checked against the app's API, evaluated, loaded and reloaded per plugin, watched,
// rolled out and installed, and a plugin tested alone. Node-only (`fs`, esbuild, `vm`); esbuild is an optional peer
// dependency, imported only here. `esbuildBuild` is esbuild's `build`, counted: an app that loads Chord builds through
// it, since Chord stops esbuild's one service of the process once idle.
export { esbuildBuild } from "../esbuild.js";
export { buildFacet } from "./build.js";
export { discoverPlugins, } from "./discover.js";
export { evaluateFacet, pluginFile } from "./evaluate.js";
export { installDependencies, installPlugin, } from "./install.js";
export { createPlugins, } from "./plugins.js";
export { createPluginRuntime, PluginError, } from "./runtime.js";
export { mapStack } from "./stack.js";
export { testPlugin } from "./testing.js";
//# sourceMappingURL=index.js.map