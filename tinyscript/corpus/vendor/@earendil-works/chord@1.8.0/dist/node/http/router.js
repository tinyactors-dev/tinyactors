// The router (slice 10 §2, D1, D2, D8): the registry `Http` that plugins contribute routes, wraps, sockets, allowed
// hosts, framers, relays and CSP sources to, and its `compose`, which builds the router every request reads: patterns
// matched segment by segment (exact before `:name` before a trailing `*`), each route's wraps resolved in phase and
// contributor order, conflicts reported with the first by plugin name winning.
import { defineRegistry } from "../../registries/index.js";
/** The registry the HTTP component defines and serves (`http.facet`, plugin `chord.http`). */
export const Http = defineRegistry("chord.http", { version: 1 });
/** A plugin socket's largest frame unless its contribution says otherwise: 1 MiB. */
const DEFAULT_MAX_PAYLOAD = 1024 * 1024;
/**
 * The methods a Web `Request` cannot carry (the Fetch standard's forbidden methods): answered 501 at the wire, a route
 * for one refused at compose.
 */
export const UNCARRIED = new Set(["CONNECT", "TRACE", "TRACK"]);
/** Builds the router from `table` (the registry's `compose`): pure, conflicts reported, the first by plugin name wins. */
export function composeRouter(table, { report }) {
    const routes = new Map();
    const sockets = emptyNode();
    const entries = [];
    const hosts = new Set();
    const framers = new Set();
    const relays = [];
    const csp = new Map();
    const scripts = [];
    const socketHandlers = new Set();
    for (const { plugin, value } of table) {
        for (const host of value.hosts ?? [])
            hosts.add(host.toLowerCase());
        for (const framer of value.framers ?? [])
            framers.add(framer);
        relays.push(...(value.relays ?? []));
        scripts.push(...(value.scripts ?? []));
        for (const [directive, sources] of Object.entries(value.csp ?? {})) {
            csp.set(directive, [...(csp.get(directive) ?? []), ...sources]);
        }
        for (const [key, route] of Object.entries(value.routes ?? {})) {
            const parsed = parseRoute(key);
            if (parsed === undefined) {
                report({ message: `route "${key}" is no "METHOD /pattern"`, plugins: [plugin] });
                continue;
            }
            if (UNCARRIED.has(parsed.method)) {
                report({ message: `route "${key}": ${parsed.method} is served for no resource (501)`, plugins: [plugin] });
                continue;
            }
            let tree = routes.get(parsed.method);
            if (tree === undefined) {
                tree = emptyNode();
                routes.set(parsed.method, tree);
            }
            const options = typeof route === "function" ? { handler: route } : route;
            const entry = {
                pattern: key,
                plugin,
                handler: options.handler,
                public: options.public === true || options.crossSite === true,
                page: options.page === true,
                crossSite: options.crossSite === true,
                segments: parsed.segments,
                wraps: [],
            };
            const taken = insert(tree, parsed.segments, entry);
            if (taken === undefined)
                entries.push(entry);
            else
                report({ message: `route "${key}" is contributed twice`, plugins: [taken.plugin, plugin] });
        }
        const maxPayload = value.maxPayload ?? DEFAULT_MAX_PAYLOAD;
        for (const [pattern, socket] of Object.entries(value.sockets ?? {})) {
            const segments = parsePattern(pattern);
            if (segments === undefined) {
                report({ message: `socket "${pattern}" is no pattern`, plugins: [plugin] });
                continue;
            }
            const { handler, public: open } = typeof socket === "function" ? { handler: socket, public: undefined } : socket;
            const entry = { pattern, plugin, handler, public: open === true, segments, maxPayload };
            const taken = insert(sockets, segments, entry);
            if (taken === undefined)
                socketHandlers.add(handler);
            else
                report({ message: `socket "${pattern}" is contributed twice`, plugins: [taken.plugin, plugin] });
        }
    }
    resolveWraps(table, entries, report);
    const get = routes.get("GET");
    const head = routes.get("HEAD");
    return {
        route: (method, path) => {
            // `HEAD` falls back to `GET` per path: an explicit `HEAD` route elsewhere hides no `GET` route.
            if (method === "HEAD")
                return orElse(head === undefined ? undefined : lookup(head, path), get, path);
            const tree = routes.get(method);
            return tree === undefined ? undefined : lookup(tree, path);
        },
        socket: (path) => lookup(sockets, path),
        hosts,
        framers,
        relays,
        csp,
        scripts,
        socketHandlers,
    };
}
function emptyNode() {
    return { exact: new Map(), param: undefined, rest: undefined, entry: undefined };
}
/** `"GET /notes/:id"` as its method and segments; `undefined` when it is none. */
function parseRoute(key) {
    const space = key.indexOf(" ");
    if (space <= 0)
        return undefined;
    const method = key.slice(0, space);
    if (!/^[A-Z]+$/.test(method))
        return undefined;
    const segments = parsePattern(key.slice(space + 1));
    return segments === undefined ? undefined : { method, segments };
}
/** A pattern's segments (`/files/*`, `/notes/:id`); `undefined` for one that is not a path or has `*` before its end. */
function parsePattern(pattern) {
    if (!pattern.startsWith("/"))
        return undefined;
    const parts = pattern.slice(1).split("/");
    const segments = [];
    for (const [index, part] of parts.entries()) {
        if (part === "*") {
            if (index !== parts.length - 1)
                return undefined;
            segments.push({ kind: "rest" });
        }
        else if (part.startsWith(":")) {
            if (part.length === 1)
                return undefined;
            segments.push({ kind: "param", name: part.slice(1) });
        }
        else {
            segments.push({ kind: "exact", text: part });
        }
    }
    return segments;
}
/** Puts `entry` at `segments` in `tree`; returns the entry already there (the first by plugin name keeps it). */
function insert(tree, segments, entry) {
    let node = tree;
    for (const segment of segments) {
        if (segment.kind === "rest") {
            if (node.rest !== undefined)
                return node.rest;
            node.rest = entry;
            return undefined;
        }
        if (segment.kind === "exact") {
            let next = node.exact.get(segment.text);
            if (next === undefined) {
                next = emptyNode();
                node.exact.set(segment.text, next);
            }
            node = next;
        }
        else {
            // `:a` and `:b` at one position share the node: one shape, so the same pattern twice is a conflict.
            node.param ??= emptyNode();
            node = node.param;
        }
    }
    if (node.entry !== undefined)
        return node.entry;
    node.entry = entry;
    return undefined;
}
/** `found`, or when it is no route the `GET` route for `path` (`HEAD`'s fallback). */
function orElse(found, get, path) {
    if (found !== undefined || get === undefined)
        return found;
    return lookup(get, path);
}
/**
 * The entry `path` matches in `tree` with its params named by the entry's own pattern, the most specific segment by
 * segment from the left (exact before `:name` before `*`); `bad_path` for a segment that does not decode, or a `:name`
 * or rest segment decoding to one containing `/`, `\` or NUL, or to `.` or `..` (a param must never be a path).
 */
function lookup(tree, path) {
    const raw = path.slice(1).split("/");
    const decoded = [];
    for (const part of raw) {
        if (!part.includes("%")) {
            decoded.push(part);
            continue;
        }
        try {
            decoded.push(decodeURIComponent(part));
        }
        catch {
            return "bad_path";
        }
    }
    const found = walk(tree, decoded, 0, []);
    if (found === undefined)
        return undefined;
    const params = {};
    let capture = 0;
    for (const segment of found.entry.segments) {
        if (segment.kind !== "param")
            continue;
        const value = found.captures[capture++];
        if (!safe(value))
            return "bad_path";
        params[segment.name] = value;
    }
    if (found.rest !== undefined) {
        const rest = decoded.slice(found.rest);
        if (!rest.every(safe))
            return "bad_path";
        params["*"] = rest.join("/");
    }
    const { segments: _segments, ...entry } = found.entry;
    return { ...entry, params };
}
/** Whether a decoded segment may be a param: no `/`, `\` or NUL, not `.` or `..`. */
function safe(segment) {
    return segment !== "." && segment !== ".." && !/[/\\\0]/.test(segment);
}
/** Depth first in precedence order: the first match found is the most specific from the left. */
function walk(node, parts, index, captures) {
    if (index === parts.length) {
        if (node.entry !== undefined)
            return { entry: node.entry, captures, rest: undefined };
        // `/files/*` matches `/files`: the rest is empty.
        return node.rest === undefined ? undefined : { entry: node.rest, captures, rest: index };
    }
    const part = parts[index];
    const exact = node.exact.get(part);
    const viaExact = exact === undefined ? undefined : walk(exact, parts, index + 1, captures);
    if (viaExact !== undefined)
        return viaExact;
    if (node.param !== undefined && part !== "") {
        const viaParam = walk(node.param, parts, index + 1, [...captures, part]);
        if (viaParam !== undefined)
            return viaParam;
    }
    return node.rest === undefined ? undefined : { entry: node.rest, captures, rest: index };
}
/** The wrap phases, outermost first. */
const PHASES = ["observe", "headers", "transform"];
/**
 * Gives every route its wraps: by phase (outermost first), within a phase in contributor (table) order; `own` ones
 * around their plugin's routes, `all` ones around every route; one naming a route nobody contributes is reported.
 */
function resolveWraps(table, routes, report) {
    const all = [];
    for (const { plugin, value } of table)
        for (const wrap of value.wraps ?? [])
            all.push({ wrap, plugin });
    all.sort((a, b) => PHASES.indexOf(a.wrap.phase) - PHASES.indexOf(b.wrap.phase));
    for (const { wrap, plugin } of all) {
        if (wrap.route !== undefined && !routes.some((route) => route.pattern === wrap.route)) {
            report({
                message: `wrap "${wrap.name}" names route "${wrap.route}", which nobody contributes`,
                plugins: [plugin],
            });
        }
    }
    for (const route of routes) {
        route.wraps = all.filter(({ wrap, plugin }) => (wrap.scope === "all" || plugin === route.plugin) &&
            (wrap.route === undefined || wrap.route === route.pattern));
    }
}
//# sourceMappingURL=router.js.map