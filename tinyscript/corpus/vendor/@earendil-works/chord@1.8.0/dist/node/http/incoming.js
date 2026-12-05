// What the component reads of a request (decision "The HTTP core is a fetch handler"): one shape for a Web `Request`
// (`fetch`) and for Chord's own Node server, so admission, routing and the baseline have one implementation. The Node
// side reads Node's own parsed headers and builds a Web `Request` only when something asks for it (a route's
// `headers` or body, a relay's `verify`).
/** `request` as the component reads it. */
export function webIncoming(request) {
    return {
        method: request.method,
        url: request.url,
        header: (name) => request.headers.get(name),
        forwarded: () => {
            for (const name of request.headers.keys())
                if (isForwarding(name))
                    return true;
            return false;
        },
        cancelled: (abort) => {
            const { signal } = request;
            if (signal.aborted)
                abort(signal.reason);
            else
                signal.addEventListener("abort", () => abort(signal.reason), { once: true });
        },
        request: () => request,
    };
}
/** Whether a (lowercased) header name says a proxy forwarded the request. */
export function isForwarding(name) {
    return name === "forwarded" || name.startsWith("x-forwarded-");
}
//# sourceMappingURL=incoming.js.map