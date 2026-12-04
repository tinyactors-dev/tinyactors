// The login actor (charts/login.scxml, run by src/login.js) against the
// real tinyactors-support server (lib/http.mjs over test/stack.mjs, with
// its stand-in GitHub and login): PKCE, the code for tokens, whoami, a
// refresh on a 401 asked for twice at once (one refresh: the server
// revokes a grant whose old refresh token comes back), a callback that is
// not this sign-in's, signing out, a restart that keeps the sign-in (also
// when the secret storage forgets), and a reload during a sign-in.
import { test, before, after } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const { tinyactors } = require("../src/actors.js");
const { startLogin, deviceSecrets, ACCESS, REFRESH } = require("../src/login.js");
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

function device({ store } = {}) {
  const secrets = new Map();
  const data = { remembered: {} };
  const opened = [], reports = [];
  const start = (options = {}) => startLogin({
    chart, server: base, clientID, redirectURI, request,
    secrets: store ? store() : { get: (k) => secrets.get(k) || "", set: (k, v) => secrets.set(k, v) },
    remembered: data.remembered, remember: (value) => (data.remembered = value),
    open: (url) => opened.push(url), onReport: (r) => reports.push(r), ...options
  });
  return { secrets, data, opened, reports, start };
}

// Obsidian's secret storage, as a phone was seen to keep it: a fresh one at
// each start of the app (nothing survives the restart).
const forgetful = () => {
  const kept = new Map();
  return { getSecret: (id) => kept.get(id) ?? null, setSecret: (id, value) => kept.set(id, value), kept };
};
// The app's local storage for the vault: survives restarts.
const localStorage = () => {
  const kept = new Map();
  return { load: (key) => (kept.has(key) ? kept.get(key) : null), save: (key, value) => (value === null ? kept.delete(key) : kept.set(key, value)), kept };
};

async function signInAs(d, login, who) {
  login.signIn();
  const url = new URL(await until("the browser", () => d.opened.at(-1)));
  return browse(url.toString(), who);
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

test("deviceSecrets: both written, the copy kept when the secret storage forgets or misses a write, both forgotten", () => {
  const local = localStorage();
  let secretStorage = forgetful();
  const store = () => deviceSecrets({ secretStorage, local });
  store().set(ACCESS, "a1");
  assert.equal(secretStorage.kept.get(ACCESS), "a1");
  assert.equal(local.kept.get(ACCESS), "a1");

  secretStorage = forgetful(); // a restart
  assert.equal(store().get(ACCESS), "a1", "the device's copy");

  secretStorage.setSecret(REFRESH, "r1");
  local.save(REFRESH, "r2"); // a rotation the secret storage lost
  assert.equal(store().get(REFRESH), "r2", "never an old refresh token");

  local.kept.clear(); // signed in before the copy existed
  assert.equal(store().get(REFRESH), "r1");

  const asynchronous = deviceSecrets({ secretStorage: { getSecret: async () => "x", setSecret: () => {} }, local });
  asynchronous.set(ACCESS, "a3");
  assert.equal(asynchronous.get(ACCESS), "a3", "a secret storage that answers with a Promise: the copy");
  const refusing = deviceSecrets({ secretStorage: { getSecret: () => { throw new Error("no"); }, setSecret: () => { throw new Error("no"); } }, local });
  const error = console.error;
  console.error = () => {};
  try { refusing.set(ACCESS, "a4"); } finally { console.error = error; }
  assert.equal(refusing.get(ACCESS), "a4", "a secret storage that throws: the copy");
  assert.equal(deviceSecrets({ secretStorage: null, local: null }).get(ACCESS), "");

  store().set(ACCESS, "");
  assert.equal(local.kept.has(ACCESS), false, "forgotten from the device's copy");
  assert.equal(secretStorage.kept.get(ACCESS), "", "and from the secret storage");
});

test("signed in across restarts when the secret storage forgets everything at each", async () => {
  const local = localStorage();
  let secretStorage = forgetful();
  const d = device({ store: () => deviceSecrets({ secretStorage, local }) });
  let login = await d.start();
  await until("signed out", () => d.reports.find((r) => r.state === "signed-out"));
  login.callback(await signInAs(d, login, "ann"));
  assert.equal((await until("signed in", () => d.reports.find((r) => r.state === "signed-in"))).login, "ann");
  login.close();

  secretStorage = forgetful(); // Obsidian restarted
  d.reports.length = 0;
  login = await d.start();
  assert.equal((await until("signed in after the restart", () => d.reports.find((r) => r.state === "signed-in"))).login, "ann");
  assert.ok(login.token(), "a token to send");

  login.signOut();
  await until("signed out", () => d.reports.find((r) => r.state === "signed-out"));
  assert.equal(local.kept.size, 0, "nothing left on the device");
  login.close();
  secretStorage = forgetful();
  d.reports.length = 0;
  login = await d.start();
  await until("still signed out", () => d.reports.find((r) => r.state === "signed-out"));
  login.close();
});

test("a reload of the plugin during a sign-in: the tokens the old instance got sign the new one in", async () => {
  const d = device();
  let starting = null; // as main.js: the new instance's login, once it is being started
  let exchanging = false, answered;
  const slow = new Promise((resolve) => (answered = resolve)); // the uplink: the answer waits for the test
  const old = await d.start({
    onTokens: () => starting && starting.then((login) => login.found()),
    request: async (r) => {
      if (!r.url.endsWith("/token")) return request(r);
      exchanging = true;
      const response = await request(r);
      await slow;
      return response;
    }
  });
  await until("signed out", () => d.reports.find((r) => r.state === "signed-out"));
  const answer = await signInAs(d, old, "bob");
  old.callback(answer);              // the code goes to the token endpoint...
  await until("the exchange", () => exchanging);
  old.close();                       // ...and the updater reloads the plugin meanwhile
  assert.ok(!d.secrets.get(ACCESS), "no tokens yet when the new instance starts");
  d.reports.length = 0;
  starting = d.start();
  const fresh = await starting;
  await until("the new instance starts signed out", () => d.reports.find((r) => r.state === "signed-out"));
  answered();
  const signedIn = await until("signed in with the old instance's tokens", () => d.reports.find((r) => r.state === "signed-in"));
  assert.equal(signedIn.login, "bob");
  assert.ok(fresh.token());
  await fresh.found();               // found again (its own sign-in, say): nothing changes
  fresh.close();
});

test("an image goes to the server in 64 KiB pieces, each reported; one whose answer is lost resumes from the server's length", async () => {
  const { PIECE_BYTES } = require("../src/core.js");
  // bob, a maintainer, signed in as the stack's own client does (its tokens are for the stack's address)
  const { BASE } = await import(new URL("test/stack.mjs", support));
  s.gateway.base = BASE;
  const token = await s.signIn("code-bob").then((tokens) => tokens.access_token).finally(() => (s.gateway.base = base));
  const bytes = new Uint8Array(200 * 1024).map((_, i) => (i * 31) & 255);
  bytes.set([0xff, 0xd8, 0xff, 0xe0]);
  const image = { name: "carts-in-pieces.jpg", contentType: "image/jpeg" };
  const sent = [];
  const log = [];
  // the network: the third request (the second piece) reaches the server, its answer does not
  let n = 0;
  const lossy = async (options) => {
    const answer = await request(options);
    log.push(`${options.method} ${new URL(options.url).searchParams.get("offset") ?? ""}`);
    if (++n === 3) throw new Error("ECONNRESET");
    return answer;
  };
  const api = client({ server: base, request: lossy, token: () => token });
  await assert.rejects(api.image("pieces", image, bytes.buffer, { onProgress: (done, total) => sent.push([done, total]) }), /could not reach/);
  assert.deepEqual(log, ["POST ", "PUT 0", `PUT ${PIECE_BYTES}`]);
  // the next attempt: the slot says what the server holds, and the rest goes from there
  const saved = await api.image("pieces", image, bytes.buffer, { onProgress: (done, total) => sent.push([done, total]) });
  assert.equal(saved.answer, "image.saved");
  assert.ok(saved.images.some((held) => held.name === image.name && held.size === bytes.length));
  assert.deepEqual(log.slice(3), ["POST ", `PUT ${2 * PIECE_BYTES}`, `PUT ${3 * PIECE_BYTES}`], "no byte sent twice");
  assert.deepEqual(sent, [[0, bytes.length], [PIECE_BYTES, bytes.length], [2 * PIECE_BYTES, bytes.length], [3 * PIECE_BYTES, bytes.length], [bytes.length, bytes.length]]);
});
