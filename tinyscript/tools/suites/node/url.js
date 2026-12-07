// node:url for the suites harness: the global URL classes (undefined where the engine has none)
// and the file URL conversions, which the host's Node.js answers (tools/suites/host.mjs).
import {request} from "tinyscript:host";

export const URL = globalThis.URL;
export const URLSearchParams = globalThis.URLSearchParams;

export function fileURLToPath(value) {
    return request("node", ["url", "fileURLToPath", typeof value === "string" ? value : value.href]);
}

// A URL object; where the engine has no URL class (quickjs-wasi), a record of the parts a file
// URL's readers use.
export function pathToFileURL(path) {
    const href = request("node", ["url", "pathToFileURL", String(path)]);
    if (typeof URL === "function") return new URL(href);
    return {href, protocol: "file:", pathname: href.slice(7), toString: () => href};
}

export default {URL, URLSearchParams, fileURLToPath, pathToFileURL};
