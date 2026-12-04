"use strict";

// Signing in to tinyactors-support: charts/login.scxml, and the two I/O
// processors it acts through -- oauth (PKCE, the token endpoint, the
// tokens in Obsidian's secret storage, whoami) and obsidian (the browser,
// reports) -- each a thin adapter over what is passed in, so main.js gives
// it Obsidian and test/ gives it stand-ins or the real server.
//
// The tokens never reach the chart: the oauth processor keeps them in
// `secrets` and answers the chart only with what it decides by (the
// status, the error, how long the access token lasts).

const { tinyactors, deferred, compile } = require("./actors.js");
const { Host } = tinyactors;
const { parseJSON } = require("./core.js");

const ACCESS = "tinyactors-news-access-token";
const REFRESH = "tinyactors-news-refresh-token";

const base64url = (bytes) => {
  let text = "";
  for (const byte of bytes) text += String.fromCharCode(byte);
  return btoa(text).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
};
const random = (size) => base64url(crypto.getRandomValues(new Uint8Array(size)));
async function challengeOf(verifier) {
  return base64url(new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(verifier))));
}

/**
 * Starts the login actor.
 *
 *   chart        the text of charts/login.scxml (tinyactors is already loaded)
 *   server       https://mcp.tinyactors.dev
 *   clientID     its client metadata document's URL; redirectURI its callback
 *   request      Obsidian's HTTP request function with throw: false, or a stand-in
 *   secrets      { get(name) -> string, set(name, value) }: Obsidian's secret storage
 *   remembered   { login, expiresAt }: what data.json says about the last sign-in
 *   remember     ({ login, expiresAt }) => void: written to data.json (no secret in it)
 *   open         (url) => void: the browser
 *   onReport     ({ state, login, maintainerOf, message }) for the settings and notices
 *   clock, timeouts { request, signIn }
 */
async function startLogin({ chart, server, clientID, redirectURI, request, secrets, remembered = {}, remember = () => {}, open, onReport = () => {},
                            clock, timeouts = {}, now = () => Date.now() }) {
  const root = String(server).replace(/\/+$/, "");
  const verifiers = new Map(); // state -> verifier, for this sign-in only
  let last = { state: "starting" };

  const form = (fields) => Object.entries(fields).map(([k, v]) => `${encodeURIComponent(k)}=${encodeURIComponent(v)}`).join("&");
  const tokenRequest = async (fields) => {
    const response = await request({ url: `${root}/token`, method: "POST", contentType: "application/x-www-form-urlencoded", body: form(fields), throw: false });
    const body = parseJSON(response.text) || {};
    if (response.status === 200 && body.access_token && body.refresh_token) {
      secrets.set(ACCESS, body.access_token);
      secrets.set(REFRESH, body.refresh_token);
      const expiresIn = Number(body.expires_in) > 0 ? Number(body.expires_in) * 1000 : -1;
      remember({ login: last.login || "", expiresAt: expiresIn > 0 ? now() + expiresIn : null });
      return ["response", { status: 200, expiresIn }];
    }
    return ["response", { status: response.status, error: body.error || "", error_description: body.error_description || "" }];
  };

  const compiled = compile("login.scxml", chart);
  let host;
  host = new Host(compiled, {
    system: "login",
    ...(clock ? { clock } : {}),
    ioProcessors: {
      oauth: deferred(() => host, async ({ event, data }) => {
        if (event === "begin") {
          const state = random(16), verifier = random(32);
          verifiers.clear(); // one sign-in at a time: an older one's callback finds nothing
          verifiers.set(state, verifier);
          return ["begun", { state, challenge: await challengeOf(verifier) }];
        }
        if (event === "exchange") {
          const verifier = verifiers.get(data.state);
          if (!verifier) return ["response", { status: 400, error: "invalid_grant", error_description: "not this device's sign-in" }];
          verifiers.delete(data.state);
          return tokenRequest({ grant_type: "authorization_code", code: data.code, code_verifier: verifier, redirect_uri: redirectURI, client_id: clientID });
        }
        if (event === "refresh") {
          const refresh = secrets.get(REFRESH);
          if (!refresh) return ["response", { status: 400, error: "invalid_grant", error_description: "no refresh token on this device" }];
          return tokenRequest({ grant_type: "refresh_token", refresh_token: refresh, client_id: clientID });
        }
        if (event === "whoami") {
          const response = await request({
            url: `${root}/mcp`, method: "POST", contentType: "application/json", throw: false,
            headers: { Accept: "application/json, text/event-stream", Authorization: `Bearer ${secrets.get(ACCESS) || ""}` },
            body: JSON.stringify({ jsonrpc: "2.0", id: 1, method: "tools/call", params: { name: "whoami", arguments: {} } })
          });
          const result = (parseJSON(response.text) || {}).result;
          const who = result && !result.isError ? result.structuredContent : null;
          if (response.status === 200 && who) {
            remember({ login: who.login, expiresAt: remembered.expiresAt ?? null });
            return ["response", { status: 200, login: who.login, maintainerOf: who.maintainerOf || [] }];
          }
          return ["response", { status: response.status === 200 ? 502 : response.status }];
        }
        if (event === "forget") {
          secrets.set(ACCESS, "");
          secrets.set(REFRESH, "");
          remember({ login: "", expiresAt: null });
          return null;
        }
        throw new Error(`oauth: no ${event}`);
      }),
      obsidian: {
        receive(send) {
          if (send.event === "open") open(send.data.url);
          else if (send.event === "report") {
            last = { ...send.data };
            onReport({ ...last });
          }
        }
      }
    }
  });
  compiled.close();

  // `remember` keeps the expiry for the next start; the actor needs it now.
  const original = remember;
  remember = (value) => {
    remembered = { ...remembered, ...value };
    original(remembered);
  };

  const params = {
    server: root, clientID, redirectURI,
    hasTokens: !!(secrets.get(ACCESS) && secrets.get(REFRESH)),
    login: remembered.login || "",
    expiresIn: remembered.expiresAt ? Math.max(remembered.expiresAt - now(), 0) : -1
  };
  if (timeouts.request) params.requestTimeout = timeouts.request;
  if (timeouts.signIn) params.signInTimeout = timeouts.signIn;
  const actor = host.spawn("login", { name: "login", params });

  return {
    host,
    actor,
    signIn: () => actor.send("sign-in"),
    signOut: () => actor.send("sign-out"),
    cancel: () => actor.send("cancel"),
    /** obsidian://tinyactors-news?code=...&state=... */
    callback: (params) => actor.send("callback", {
      code: params.code || "", state: params.state || "", error: params.error || "", error_description: params.error_description || ""
    }),
    /** The access token now, or "". */
    token: () => (last.state === "signed-out" ? "" : secrets.get(ACCESS) || ""),
    /** After a 401: true when there is a fresh token to try again with. */
    async refresh() {
      try {
        const [event] = await actor.ask("token.stale", undefined, { signal: AbortSignal.timeout(2 * 60 * 1000) });
        return event === "token.fresh";
      } catch (_) {
        return false;
      }
    },
    status: () => ({ ...last }),
    close() {
      host.close();
    }
  };
}

module.exports = { startLogin, ACCESS, REFRESH, challengeOf };
