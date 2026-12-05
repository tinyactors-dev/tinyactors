// The HTTP component (slice 10 §2; decisions "The HTTP core is a fetch handler", "The HTTP server is a native object",
// "The HTTP component's security baseline", "Settings are arguments, extensions are registries"): `createHttp` takes
// the app's settings (where to listen, the links endpoint, the close bound) and builds one Web-standard handler,
// `fetch`, from the registries its facet serves (`Http`, `Authenticators`), an upgrade adapter for Node (`upgrade`), and
// the facet, whose host-lifetime listener object is Chord's own Node server. Every request is admitted (provenance), routed,
// checked for foreign origins, authenticated unless foreign, and served in one `host.root` scope with its principal
// that lasts until its body is delivered (a routed one in a `chord.http` span with an adapter, slice 9); every answer
// carries the default headers.
import { awaitWithContext, withAbortSignal, withoutAbortSignal, withTelemetry, } from "../../context/index.js";
import { local } from "../../contracts/index.js";
import { isChordError } from "../../data/index.js";
import { defineFacet } from "../../host/index.js";
import { hostAttribute, OpenSpan, parentOf, spanFailed, untraced } from "../../telemetry.js";
import { admit, isForeign, isNavigation, originAccepted, refused, } from "./admission.js";
import { Authenticators, authenticate, composeAuthenticators } from "./authenticate.js";
import { DefaultHeaders, Nonces } from "./headers.js";
import { webIncoming } from "./incoming.js";
import { connectionOf, NodeIncoming, NodeListener } from "./node.js";
import { HttpFailure, WebRequest } from "./request.js";
import { answerOf, errorAnswer, webResponse } from "./response.js";
import { composeRouter, Http } from "./router.js";
import { Upgrades } from "./upgrades.js";
/** Builds the HTTP component on `host` (a request's scope is a `host.root` with its principal). */
export function createHttp(host, options, context) {
    return new Component(host, options, context);
}
/** The listener: a host-lifetime object of plugin `chord.http` whose native is Chord's own Node server. */
export const HttpListener = local("chord.http.listener", { version: 1, params: {}, members: {} });
/** `close`'s bound unless `closeTimeout` says otherwise: 30 s. */
const CLOSE_TIMEOUT = 30_000;
/** Who threw out of a route itself (no wrap). */
const ROUTE = { kind: "route" };
class Component {
    facet;
    upgrade;
    #host;
    #options;
    /** The `chord.host` of its `chord.http` spans: its host's. */
    #spanHost;
    #onError;
    #context;
    /** The component's context without its cancellation: each request's scope adds its own signal. */
    #base;
    #defaults = new DefaultHeaders();
    #nonces = new Nonces();
    #upgrades = new Upgrades();
    #running = new Set();
    /** The registries while they resolve (once; again after a failed try), then the values themselves. */
    #resolving;
    #registries;
    /** Aborted at `close`: the router's watch. */
    #closing = new AbortController();
    #closed;
    #listening = Promise.withResolvers();
    constructor(host, options, context) {
        this.#host = host;
        this.#options = options;
        this.#spanHost = hostAttribute(host.address);
        this.#onError = options.onError;
        this.#context = context;
        this.#base = withoutAbortSignal(context);
        this.#listening.promise.catch(() => { });
        this.upgrade = (message, socket, head) => {
            socket.on("error", () => socket.destroy());
            void this.#upgrade(message, socket, head).catch(() => socket.destroy());
        };
        const { listen } = options;
        this.facet = defineFacet((facet) => {
            facet.serve(Http, { compose: composeRouter });
            facet.serve(Authenticators, { compose: composeAuthenticators });
            if (listen === undefined)
                return;
            facet.serve(HttpListener, (_params, self) => {
                self.open((opening) => this.#listen(listen, opening), async (listener, _reason, closing) => {
                    listener.stop();
                    await this.close(closing);
                    await listener.closed();
                });
                return {};
            });
        });
    }
    async fetch(request, connection = {}) {
        const { answer, finished } = await this.serve(webIncoming(request), connection);
        // A whole body is out of the component's hands once its `Response` is; a pulled one ends when it is read.
        if (answer.body instanceof ReadableStream)
            return webResponse({ ...answer, body: tracked(answer.body, finished) });
        finished();
        return webResponse(answer);
    }
    listening(context) {
        return awaitWithContext(this.#listening.promise, context);
    }
    close(context) {
        this.#closed ??= this.#close(context);
        return this.#closed;
    }
    /**
     * Serves `request`: its answer, and what its consumer calls once the body is written or abandoned. Never throws:
     * whatever fails answers (503 before the host's `load` or while closing, 403, 404, 500 reported).
     */
    async serve(request, connection) {
        const controller = new AbortController();
        const finished = Promise.withResolvers();
        const running = { controller, done: finished.promise };
        this.#running.add(running);
        request.cancelled((reason) => controller.abort(reason));
        let answer;
        try {
            const served = await this.#serve(request, connection, controller, finished.promise);
            answer = served.answer;
            // The request is over once its consumer finished and its scope (if it got one) ended.
            if (served.scope !== undefined)
                running.done = Promise.all([finished.promise, served.scope]);
        }
        catch {
            answer = this.refusal(500);
        }
        void running.done.then(() => this.#running.delete(running));
        return { answer, finished: () => finished.resolve() };
    }
    /** The answer for a refused or failed request, outside any scope, with the default headers. */
    refusal(status, admitted, router, head = false) {
        return errorAnswer(status, this.#defaults.of(admitted, router, this.#nonces.next()), undefined, head);
    }
    /** The steps of `serve`: closing, the registries, admission, the route, origins, the principal, then the scope. */
    async #serve(request, connection, controller, finished) {
        const head = request.method === "HEAD";
        if (this.#closing.signal.aborted)
            return { answer: this.refusal(503, undefined, undefined, head) };
        let registries;
        try {
            registries = this.#registries ?? (await this.#resolve());
        }
        catch {
            return { answer: this.refusal(503, undefined, undefined, head) };
        }
        if (this.#closing.signal.aborted)
            return { answer: this.refusal(503, undefined, undefined, head) };
        const router = registries.router.value;
        const admission = admit(request, connection, router.hosts, router.relays);
        if (refused(admission)) {
            if (admission.failed !== undefined)
                this.#hookFailed("relay", admission.failed.relay, admission.failed.error);
            return { answer: this.refusal(403, undefined, router, head) };
        }
        // A fresh script nonce per response (decision "A CSP nonce per response").
        const webRequest = new WebRequest(request, admission, this.#nonces.next(), connection.remoteAddress);
        const match = router.route(request.method, webRequest.path);
        if (match === "bad_path" || match === undefined) {
            return { answer: this.refusal(match === undefined ? 404 : 400, admission, router, head) };
        }
        webRequest.params = match.params;
        const foreign = isForeign(request);
        if (!match.crossSite && !originAccepted(request.method, request, admission.origin)) {
            return { answer: this.refusal(403, admission, router, head) };
        }
        let principal;
        // Foreign requests are never authenticated but a top-level navigation to a page; a cross-site route never is.
        const authenticators = registries.authenticators.value;
        if (authenticators.length > 0 &&
            !match.crossSite &&
            (!foreign || (match.page && isNavigation(request.method, request)))) {
            principal = await this.#principal(registries, webRequest, controller.signal);
            if (this.#closing.signal.aborted || controller.signal.aborted) {
                return { answer: this.refusal(503, admission, router, head) };
            }
        }
        // Deny by default (decision "The app kit, point 3"): no plugin code runs for nobody unless the route is public.
        if (principal === undefined && !match.public)
            return { answer: this.refusal(401, admission, router, head) };
        const answered = Promise.withResolvers();
        const span = this.#span(request, match, admission);
        const base = withAbortSignal(controller.signal, this.#base);
        const scope = this.#host
            .root(async (ctx) => {
            answered.resolve(await this.#run(request, webRequest, match, admission, router, foreign, ctx));
            // The scope lasts until the body is written or abandoned (a `bytes` body reads in it).
            await finished;
        }, span === undefined ? base : withTelemetry(span.span, base), { principal })
            .catch(() => {
            // The scope was sealed (a disconnect, `close`) before it answered: the request is over.
            answered.resolve(this.refusal(503, admission, router, head));
        });
        const answer = await answered.promise;
        if (span !== undefined) {
            span.span.setAttributes({ status: answer.status });
            if (answer.status >= 500)
                spanFailed(span.span, "http_failed", `status ${answer.status}`);
            void scope.then(() => span.end());
        }
        return { answer, scope };
    }
    /**
     * A routed request's `chord.http` span (its method and route pattern; its path never: it may carry ids or secrets):
     * a root of the adapter, or the child of a W3C `traceparent` (and its `tracestate`) of a request a contributed relay
     * verified, never a browser's; none without an adapter that records.
     */
    #span(request, match, admission) {
        const adapter = this.#options.telemetry;
        if (adapter === undefined || untraced(adapter))
            return undefined;
        const attributes = { "chord.host": this.#spanHost, method: request.method, route: match.pattern };
        const traceparent = admission.provenance.kind === "relayed" ? traceHeader(request, "traceparent") : undefined;
        if (traceparent === undefined)
            return new OpenSpan(adapter, "chord.http", attributes);
        const tracestate = traceHeader(request, "tracestate");
        const carrier = tracestate === undefined ? { traceparent } : { traceparent, tracestate };
        return new OpenSpan(parentOf(carrier, adapter), "chord.http", attributes);
    }
    /** Runs the wraps and the route in the request's scope `ctx`, and makes its answer (a failure: a reported 500). */
    async #run(incoming, request, match, admitted, router, foreign, ctx) {
        let response;
        try {
            response = await chainOf(match, ctx)(request);
        }
        catch (error) {
            response = this.#failure(error, match);
        }
        // Downloads are never another site's to take (rule 6).
        if (response.kind === "bytes" && foreign)
            response = { kind: "error", status: 403 };
        const failed = (error) => this.#onError({ kind: "response_failed", pattern: match.pattern, error });
        try {
            return answerOf(response, incoming, this.#defaults.of(admitted, router, request.nonce), ctx, failed);
        }
        catch (error) {
            failed(error);
            return this.refusal(500, admitted, router, request.method === "HEAD");
        }
    }
    /** What an error escaping the chain answers: its `HttpFailure`'s status, else a reported 500 without its message. */
    #failure(error, match) {
        const thrown = error instanceof Thrown ? error : new Thrown(ROUTE, match.plugin, error);
        if (thrown.cause instanceof HttpFailure)
            return { kind: "error", status: thrown.cause.status };
        // Chord refused the caller (an anonymous scope's remote object, a route's `authorize`): no failure of the route.
        if (isChordError(thrown.cause, "forbidden"))
            return { kind: "error", status: 403 };
        if (thrown.by.kind === "route") {
            this.#onError({ kind: "route_failed", pattern: match.pattern, plugin: thrown.plugin, error: thrown.cause });
        }
        else {
            this.#onError({ kind: "wrap_failed", name: thrown.by.name, plugin: thrown.plugin, error: thrown.cause });
        }
        return { kind: "error", status: 500 };
    }
    /**
     * The principal the authenticators give `request`; one that throws is reported and skipped. Raced against `signal`
     * (a disconnect, `close`'s seal): an authenticator ignoring it no longer holds the request; the caller sees the
     * abort and answers 503.
     */
    async #principal(registries, request, signal) {
        const failed = (plugin, error) => this.#hookFailed("authenticate", plugin, error);
        const context = withAbortSignal(signal, this.#base);
        const authenticating = authenticate(registries.authenticators.value, request, failed, context);
        // The registry's values are typed by no principal type: an app's authenticators return its principals.
        return (await awaitWithContext(authenticating, context).catch(() => undefined));
    }
    #hookFailed(hook, plugin, error) {
        this.#onError({ kind: "hook_failed", hook, ...(plugin === undefined ? {} : { plugin }), error });
    }
    /** The registries: resolved once, after the host's `load` (`not_ready` before it); a failed try is tried again later. */
    #resolve() {
        this.#resolving ??= Promise.all([
            this.#host.registry(Http, this.#context),
            this.#host.registry(Authenticators, this.#context),
        ]).then(([router, authenticators]) => {
            this.#registries = { router, authenticators };
            // A close may come first: nothing to follow then (Astra's recheck R4: the stopped watch threw unhandled).
            this.#follow(router).catch(() => { });
            return this.#registries;
        }, (error) => {
            this.#resolving = undefined;
            throw error;
        });
        return this.#resolving;
    }
    /** Follows the router until `close`: connections its changes no longer admit are terminated. */
    async #follow(router) {
        if (this.#closing.signal.aborted)
            return;
        const watch = await router.watch(withAbortSignal(this.#closing.signal, this.#base));
        if (this.#closing.signal.aborted)
            return;
        watch.start(async (call) => {
            if (call.kind === "value")
                this.#upgrades.revoke(call.value);
        });
    }
    /** One upgrade, tracked from its arrival: refused while closing, else admitted and checked, then handed out. */
    async #upgrade(message, stream, head) {
        const controller = new AbortController();
        // A client gone while its upgrade authenticates aborts that work (Astra's recheck R1, Sol's N5).
        const gone = () => controller.abort(new Error("http: the client disconnected"));
        if (stream.destroyed)
            gone();
        else {
            // A clean disconnect (FIN) is seen only by reading: nothing reads a detached upgrade socket, so start it
            // (Fable's second recheck: `end()` while authenticating went unnoticed).
            stream.once("close", gone);
            stream.once("end", gone);
            stream.read(0);
        }
        const running = { controller, done: Promise.resolve() };
        const work = this.#upgradeSteps(message, stream, head, controller.signal);
        running.done = work;
        this.#running.add(running);
        try {
            await work;
        }
        finally {
            stream.removeListener("close", gone);
            stream.removeListener("end", gone);
            this.#running.delete(running);
        }
    }
    /** The steps of an upgrade (the same rules as a request's; a socket needs a principal), checked again at hand-out. */
    async #upgradeSteps(message, stream, head, signal) {
        if (this.#closing.signal.aborted)
            return refuse(stream, 503);
        const request = NodeIncoming.of(message);
        if (!(request instanceof NodeIncoming))
            return refuse(stream, request.status);
        let registries;
        try {
            registries = this.#registries ?? (await this.#resolve());
        }
        catch {
            return refuse(stream, 503);
        }
        if (this.#closing.signal.aborted || signal.aborted)
            return refuse(stream, 503);
        const before = registries.router.value;
        const connection = connectionOf(message);
        const admission = admit(request, connection, before.hosts, before.relays);
        if (refused(admission)) {
            if (admission.failed !== undefined)
                this.#hookFailed("relay", admission.failed.relay, admission.failed.error);
            return refuse(stream, 403);
        }
        const sent = request.header("origin");
        if (isForeign(request) || (sent !== null && sent !== admission.origin))
            return refuse(stream, 403);
        const webRequest = new WebRequest(request, admission, this.#nonces.next(), connection.remoteAddress);
        const principal = await this.#principal(registries, webRequest, signal);
        if (this.#closing.signal.aborted || signal.aborted)
            return refuse(stream, 503);
        // The router now: a host, a relay or a socket removed while authenticating refuses the upgrade.
        const router = registries.router.value;
        const { allowed, relay } = admission;
        if ((allowed !== undefined && !router.hosts.has(allowed)) ||
            (relay !== undefined && !router.relays.includes(relay))) {
            return refuse(stream, 403);
        }
        const { links } = this.#options;
        if (links !== undefined && webRequest.path === links.path) {
            // The links endpoint always needs a principal: a link acts as one.
            if (principal === undefined)
                return refuse(stream, 401);
            let options;
            try {
                options =
                    (typeof links.options === "function" ? links.options(webRequest, principal) : links.options) ?? {};
            }
            catch (error) {
                this.#hookFailed("links.options", undefined, error);
                return refuse(stream, 403);
            }
            const admitted = { allowed, relay, principal, ...options };
            const opened = (close) => {
                try {
                    return links.opened?.(webRequest, principal, close);
                }
                catch (error) {
                    this.#hookFailed("links.opened", undefined, error);
                    return undefined;
                }
            };
            return this.#upgrades.link(message, stream, head, admitted, this.#host, this.#context, opened);
        }
        const match = router.socket(webRequest.path);
        if (match === "bad_path")
            return refuse(stream, 400);
        if (match === undefined)
            return refuse(stream, 404);
        if (principal === undefined && !match.public)
            return refuse(stream, 401);
        webRequest.params = match.params;
        const fail = ({ pattern, plugin, error }) => this.#onError({ kind: "socket_failed", pattern, plugin, error });
        const admitted = { allowed, relay, principal, match, request: webRequest };
        this.#upgrades.socket(message, stream, head, admitted, this.#host, this.#context, fail);
    }
    /** The listener's open: Chord's own Node server listening at `listen`. */
    async #listen(listen, context) {
        const listener = await NodeListener.listen(this, listen, context);
        this.#listening.resolve(listener.address);
        return listener;
    }
    /** `close`: refuses from now on, then waits for sockets and running requests until the deadline, then seals. */
    async #close(context) {
        this.#closing.abort();
        this.#listening.reject(new Error("http: closed"));
        const timeout = this.#options.closeTimeout ?? CLOSE_TIMEOUT;
        const signal = context.abortSignal;
        let timer;
        let aborted;
        const deadline = new Promise((resolve) => {
            // Already aborted: no wait at all (Sol's recheck N9).
            if (signal?.aborted)
                return resolve();
            timer = setTimeout(resolve, timeout);
            aborted = () => resolve();
            signal?.addEventListener("abort", aborted, { once: true });
        });
        const running = Promise.all([...this.#running].map(({ done }) => done));
        await Promise.race([Promise.all([this.#upgrades.close(deadline), running]), deadline]);
        clearTimeout(timer);
        if (aborted !== undefined)
            signal?.removeEventListener("abort", aborted);
        for (const { controller } of this.#running)
            controller.abort(new Error("http: closed"));
    }
}
/**
 * `stream` as read by its consumer, `finished` called once it is read to its end, failed or cancelled (a mounted
 * handler's `bytes` body: the request's scope lasts until then).
 */
function tracked(stream, finished) {
    const reader = stream.getReader();
    // The owned stream ending (read whole, or errored by the scope's seal) ends the request too, whether or not its
    // consumer pulls again (Sol's second recheck B: an aborted `Response` nobody touched kept its request and scope).
    reader.closed.then(finished, finished);
    return new ReadableStream({
        pull: async (controller) => {
            try {
                const next = await reader.read();
                if (next.done) {
                    controller.close();
                    finished();
                }
                else {
                    controller.enqueue(next.value);
                }
            }
            catch (error) {
                controller.error(error);
                finished();
            }
        },
        cancel: async (reason) => {
            finished();
            await reader.cancel(reason);
        },
    }, { highWaterMark: 0 });
}
/**
 * The longest W3C trace header taken from a relayed request (`traceparent` is 55 characters, `tracestate` at most 512):
 * the relay forwards what the browser sent unless it strips them, so they are bounded as a link's carrier is (review L2).
 */
const TRACE_HEADERS = { traceparent: 256, tracestate: 512 };
/** Printable ASCII, as a link's carrier. */
const PRINTABLE = /^[\x20-\x7e]*$/;
/** A W3C trace header of `request`, when present, within its bound and printable; otherwise none (ignored). */
function traceHeader(request, name) {
    const value = request.header(name);
    if (value === null || value.length > TRACE_HEADERS[name] || !PRINTABLE.test(value))
        return undefined;
    return value;
}
/** Refuses an upgrade with `status` and closes its connection. */
function refuse(stream, status) {
    stream.end(`HTTP/1.1 ${status} ${STATUS[status] ?? ""}\r\nConnection: close\r\nContent-Length: 0\r\n\r\n`);
}
/** The reason phrases of the statuses an upgrade is refused with. */
const STATUS = {
    400: "Bad Request",
    401: "Unauthorized",
    403: "Forbidden",
    404: "Not Found",
    501: "Not Implemented",
    503: "Service Unavailable",
};
/** Who threw out of a request's chain: the route, or a wrap (by name), with its plugin. */
class Thrown extends Error {
    by;
    plugin;
    constructor(by, plugin, cause) {
        super("thrown", { cause });
        this.by = by;
        this.plugin = plugin;
    }
}
/** The route of `match` inside its wraps (outermost first), each throw tagged with who threw it. */
function chainOf(match, ctx) {
    let next = tagged(match.handler, match.plugin, ctx);
    for (let index = match.wraps.length - 1; index >= 0; index--) {
        const { wrap, plugin } = match.wraps[index];
        const inner = next;
        next = async (request) => {
            try {
                return await wrap.wrap(request, inner, ctx);
            }
            catch (error) {
                if (error instanceof Thrown)
                    throw error;
                throw new Thrown({ kind: "wrap", name: wrap.name }, plugin, error);
            }
        };
    }
    return next;
}
/** `route` with its throws tagged as the route's. */
function tagged(route, plugin, ctx) {
    return async (request) => {
        try {
            return await route(request, ctx);
        }
        catch (error) {
            throw new Thrown(ROUTE, plugin, error);
        }
    };
}
//# sourceMappingURL=http.js.map