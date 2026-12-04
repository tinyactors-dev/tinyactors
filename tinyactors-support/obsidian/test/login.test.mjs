// The login actor (charts/login.scxml, run by src/login.js) against the
// real tinyactors-support server (lib/http.mjs over test/stack.mjs, with
// its stand-in GitHub and login): PKCE, the code for tokens, whoami, a
// refresh on a 401 asked for twice at once (one refresh: the server
// revokes a grant whose old refresh token comes back), a callback that is
// not this sign-in's, signing out, and a restart that keeps the sign-in.
import { test, before, after } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const { tinyactors } = require("../src/actors.js");
const { startLogin, ACCESS, REFRESH } = require("../src/login.js");
const { client } = require("../src/core.js");
const chart = readFileSync(new URL("../charts/login.scxml", import.meta.url), "utf8");

// SUPPORT_DIR: another checkout of tinyactors-support to test against (default: this one).
const support = process.env.SUPPORT_DIR ? new URL(`file://${process.env.SUPPORT_DIR.replace(/\/?$/, "/")}`) : new URL("../../", import.meta.url);
const { serve } = await import(new URL("lib/http.mjs", support));
const { stack } = await import(new URL("test/stack.mjs", support));

const redirectURI = "https://mcp.tinyactors.dev/obsidian/callback";
let s, server, base, clientID;

// Obsidian's HTTP request function with throw: false, over fetch.
async function request({ url, method = "GET", body, contentType, headers = {} }) {
  const response = await fetch(url, { method, body, headers: { ...headers, ...(contentType ? { "Content-Type": contentType } : {}) }, redirect: "manual" });
  const bytes = await response.arrayBuffer();
  return { status: response.status, text: new TextDecoder().decode(bytes), arrayBuffer: bytes };
}

before(async () => {
  await tinyactors.init(readFileSync(new URL("../node_modules/@tinyactors/wasm/tinyactors.wasm", import.meta.url)));
  s = await stack();
  server = await serve({ support: s.support, gateway: s.gateway, standinUsers: ["ann", "bob"] });
  base = `http://127.0.0.1:${server.address().port}`;
  s.gateway.base = base;
  // The plugin's client id is a metadata document on the live server; here
  // the same redirect registered (RFC 7591), which the server treats alike.
  const registered = await (await fetch(`${base}/register`, { method: "POST", headers: { "content-type": "application/json" },
    body: JSON.stringify({ client_name: "tinyactors news (Obsidian)", redirect_uris: [redirectURI] }) })).json();
  clientID = registered.client_id;
});
after(async () => { server.close(); await s.support.close(); });

const until = async (what, check, ms = 10_000) => {
  for (const end = Date.now() + ms; Date.now() < end; await new Promise((r) => setTimeout(r, 10))) {
    const value = check();
    if (value) return value;
  }
  throw new Error(`timed out waiting for ${what}`);
};

function device() {
  const secrets = new Map();
  const data = { remembered: {} };
  const opened = [], reports = [];
  const start = () => startLogin({
    chart, server: base, clientID, redirectURI, request,
    secrets: { get: (k) => secrets.get(k) || "", set: (k, v) => secrets.set(k, v) },
    remembered: data.remembered, remember: (value) => (data.remembered = value),
    open: (url) => opened.push(url), onReport: (r) => reports.push(r)
  });
  return { secrets, data, opened, reports, start };
}

// The browser: the authorization page, the stand-in login as `who`, and the
// redirect to the plugin's callback, whose query Obsidian hands the plugin.
async function browse(url, who) {
  const toLogin = await fetch(url, { redirect: "manual" });
  assert.equal(toLogin.status, 302, await toLogin.text());
  const state = new URL(toLogin.headers.get("location")).searchParams.get("state");
  const chosen = await fetch(`${base}/login/choose?state=${state}&login=${who}`, { redirect: "manual" });
  const callback = await fetch(chosen.headers.get("location"), { redirect: "manual" });
  const back = new URL(callback.headers.get("location"));
  assert.equal(`${back.origin}${back.pathname}`, redirectURI);
  return Object.fromEntries(back.searchParams);
}

test("signs in with PKCE, refreshes once for two 401s, survives a restart, signs out", async () => {
  const d = device();
  let login = await d.start();
  await until("signed out", () => d.reports.find((r) => r.state === "signed-out"));

  login.signIn();
  const url = new URL(await until("the browser", () => d.opened[0]));
  assert.equal(url.origin + url.pathname, `${base}/authorize`);
  assert.equal(url.searchParams.get("code_challenge_method"), "S256");
  assert.equal(url.searchParams.get("client_id"), clientID);
  assert.equal(url.searchParams.get("redirect_uri"), redirectURI);
  const answer = await browse(url.toString(), "bob");
  assert.equal(answer.state, url.searchParams.get("state"), "the state comes back");

  login.callback({ ...answer, state: "someone-else's" });           // not this sign-in's: ignored
  login.callback(answer);
  const signedIn = await until("signed in", () => d.reports.find((r) => r.state === "signed-in"));
  assert.equal(signedIn.login, "bob");
  assert.ok(d.secrets.get(ACCESS) && d.secrets.get(REFRESH), "tokens in the secret storage");
  assert.ok(!JSON.stringify(d.data.remembered).includes(d.secrets.get(ACCESS)), "no token in the plugin's data");
  assert.equal(d.data.remembered.login, "bob");
  assert.ok(d.data.remembered.expiresAt > Date.now());

  // The access token goes stale; two requests find out at once.
  const before = d.secrets.get(ACCESS);
  d.secrets.set(ACCESS, `${before.split(".")[0]}.not-the-token`);
  const api = client({ server: base, request, token: login.token, refresh: login.refresh });
  const whoami = () => api.send("POST", "/mcp", {
    contentType: "application/json", accept: "application/json, text/event-stream",
    body: JSON.stringify({ jsonrpc: "2.0", id: 1, method: "tools/call", params: { name: "whoami", arguments: {} } }) });
  const [first, second] = await Promise.all([whoami(), whoami()]);
  for (const answer of [first, second]) assert.equal(answer.body.result.structuredContent.login, "bob", "each retried with the fresh token");
  assert.notEqual(d.secrets.get(ACCESS), before);
  assert.equal((await whoami()).body.result.structuredContent.login, "bob", "the grant was not revoked: one refresh");

  // A restart: the actor is spawned again from what the device kept.
  login.close();
  d.reports.length = 0;
  login = await d.start();
  assert.equal((await until("signed in again", () => d.reports.find((r) => r.state === "signed-in"))).login, "bob");

  login.signOut();
  await until("signed out", () => d.reports.find((r) => r.state === "signed-out"));
  assert.equal(d.secrets.get(ACCESS), "");
  assert.equal(login.token(), "");
  assert.equal(await login.refresh(), false, "no refresh after signing out");
  login.close();
});

test("a code refused by the server, or an error from the authorization, signs nobody in", async () => {
  const d = device();
  const login = await d.start();
  login.signIn();
  const url = new URL(await until("the browser", () => d.opened[0]));
  login.callback({ state: url.searchParams.get("state"), code: "0123456789ab.forged" });
  const out = await until("refused", () => d.reports.find((r) => r.state === "signed-out" && r.message));
  assert.match(out.message, /did not take the sign-in: invalid_grant/);

  login.signIn();
  const again = new URL(await until("the browser again", () => d.opened[1]));
  login.callback({ state: again.searchParams.get("state"), error: "access_denied" });
  assert.match((await until("denied", () => d.reports.filter((r) => r.state === "signed-out" && /access_denied/.test(r.message))[0])).message, /said no/);
  assert.equal(d.secrets.get(ACCESS) || "", "");
  login.close();
});
