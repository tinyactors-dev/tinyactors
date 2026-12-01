# The third-party pilot: phases A, B and C

The verifier (docs/PLAN.md, decision 9) run against real, third-party
production services: Amp (an MCP server at `https://ampcode.com/mcp` with its
authorization server `https://auth.ampcode.com`, WorkOS AuthKit) and Claude as
an MCP client (its Client ID Metadata Document at
`https://claude.ai/oauth/mcp-oauth-client-metadata`). The purpose is to learn
what the verifier and its binding schemas need for real setups.

## Phase A: no sign-in, no inbound connections (done)

    mise exec -- node verify/pilot/run.mjs verify/targets/pilot-claude-cimd.xml
    mise exec -- node verify/pilot/run.mjs verify/targets/pilot-amp.xml
    mise exec -- node verify/pilot/run.mjs verify/targets/pilot-amp.xml --replay

Run Claude's first: Amp's run reads the client document from
`build/verify/pilot-claude-cimd.json`. `--replay` judges the last live run's
recorded replies again with the current charts and sends nothing; use it after
changing a judgement.

What a live run sends (`verify/pilot/network.mjs`): a generic User-Agent, at
most one request a second per host, a budget per host (`PILOTS` in
`verify/pilot/run.mjs`), and nothing more once a host answers 429, 503 with
Retry-After, or a page asking automated clients to stop. Every request carries
only invalid input or public documents: no sign-in, no real code or token, no
client identifier URL on a private address. Each authorization request is one
GET whose first response is judged; no redirect is followed, so nothing
reaches a client's redirect URI. The log of every exchange is
`verify/pilot/log/<target>.jsonl`.

Outputs: `evidence/verify-pilot-*.xml`, `build/verify/pilot-*.html`.

## Phase B: Amp with a person signed in (designed, not run)

**Ready on the public verifier host** (docs/PLAN.md, decision 13;
`site/public/README.md`): the client metadata document and redirect URI are
`https://ta-oauth-public.exe.xyz/pilot/amp/...`, the sign-in goes through a
callback there instead of a pasted URL (`site/public/callback-sign-in.mjs`,
the `sign-in` contract), and `site/public/pilot.sh b amp` runs the server
charts against Amp. The design below is what it replaced.

The verifier holds no Amp account and cannot be reached from the internet. A
person who has an Amp account signs in on their own device, and the verifier
talks to them through the **manual-sign-in** binding: its contract is
in `verify/contracts/processors.xsd` (processor `manual-sign-in`), and
`verify/bindings/pilot-manual-sign-in.mjs` implements it in a terminal.

| Message | Direction | What it does |
|---|---|---|
| `manual-sign-in.device` | request | shows the person a device authorization's user code and verification URI; answered at once with `manual-sign-in.shown` |
| `manual-sign-in.outcome` | event | the person reports approved, denied or abandoned, while the chart polls the token endpoint |
| `manual-sign-in.browser` | request | the person opens an authorization request in their own browser, signs in, and pastes back the URL the browser was sent to (`manual-sign-in.returned`) |
| `manual-sign-in.ask` | request | a question about what the person saw (does the consent page show the client's host?), answered with `manual-sign-in.answered` |
| `manual-sign-in.failed` | reply | the person could not be reached or gave up |

The binding never sees the person's credentials or pages.

### Steps for the person

1. **Host a client metadata document** at an https URL you control (a static
   page on your own domain or GitHub Pages; the URL is the client ID):

   ```json
   {
     "client_id": "https://YOUR-HOST/verifier/client.json",
     "client_name": "OAuth verifier (test)",
     "client_uri": "https://YOUR-HOST/",
     "redirect_uris": ["https://YOUR-HOST/verifier/callback"],
     "grant_types": ["urn:ietf:params:oauth:grant-type:device_code",
                     "authorization_code", "refresh_token"],
     "response_types": ["code"],
     "token_endpoint_auth_method": "none"
   }
   ```

   The callback page need not do anything: only its URL, with the code, is
   pasted back. Serve it as `application/json` with status 200.
2. **Check that the device grant is enabled for a CIMD client.** Amp answered
   Claude's client `unauthorized_client: Device authorization is not enabled
   for this application`. That may come from Claude's document (it lists no
   device grant) or from a setting at Amp. The run's first request asks for a
   device authorization as your client; when it is refused the same way, the
   run uses the browser flow (step 4) instead.
3. **Write the descriptor** `verify/targets/pilot-amp-signed-in.xml`: the
   phase A descriptor plus your client
   (`<v:client purpose="cimd-own" id="https://YOUR-HOST/verifier/client.json"
   auth-method="none" redirect-uri="https://YOUR-HOST/verifier/callback"/>`)
   and `<v:binding name="manual-sign-in"
   module="../bindings/pilot-manual-sign-in.mjs"/>`.
4. **Run it** in a terminal you watch (the runner's phase B plan is still to
   be written: the charts below, and loading the binding). When the terminal
   shows a user code, open the URL on your own device, sign in to Amp with
   your own account and approve; type `approved`. For the browser flow, open
   the URL it prints, sign in, approve, and paste the address your browser
   ends on. Answer its questions about the consent page.
5. **Clean up**: the run revokes every token it obtained; you can also remove
   the app's authorization in your Amp settings and delete the document.

### What phase B checks (about 25 to 40 requests)

- **Device flow** (RFC 8628): the device authorization response's members;
  polling before approval gives `authorization_pending`, one deliberately fast
  poll `slow_down`; after approval the token response (`access_token`,
  `token_type`, `expires_in`, `refresh_token` with `offline_access`, an ID
  token with `openid`), `Cache-Control: no-store` (OAuth 2.1, the token response); the ID
  token's signature against the JWK set, `iss`, `aud`, `exp`, `iat`; a
  denied approval gives `access_denied`.
- **Authorization code with PKCE, through the person's browser**: `iss` and
  `state` on the redirect; the code redeemed once, a second redemption
  refused (and whether the first tokens are revoked); a wrong
  `code_verifier` refused. **The open question from phase A:** a request
  without `code_challenge` went on to sign-in; with a person signed in, does
  it end in a code, and is that code redeemable without a verifier? (OAuth
  2.1 4.1.1: MUST reject.)
- **The MCP endpoint with the token**: `initialize` succeeds; the token in
  the query is not accepted (OAuth 2.1: no tokens in the query string); a tampered token gets 401 (and,
  as phase A found, whether `error="invalid_token"` is ever sent); whether a
  token for another resource, or one issued without `resource`, is refused
  (RFC 8707, MCP: audience binding).
- **UserInfo** with the token; **refresh** (rotation: the old refresh token
  refused afterwards, RFC 9700 4.14.2); **revocation** of the refresh token,
  then refresh refused (RFC 7009); **token exchange** with the access token
  as subject (phase A saw `unauthorized_client` for a public client).
- **Introspection** stays not observable: it requires client authentication,
  and a CIMD client cannot hold a secret (Amp lists no `private_key_jwt`).
- **The consent page** (asked of the person): the client's host shown (CIMD,
  OAuth phishing considerations: SHOULD), the redirect URI's host shown (MCP security best practices).

## Phase C: Claude as an MCP client (designed, not run)

**Ready on the public verifier host** (`site/public/README.md`): the client
verifier's chart answers at `https://ta-oauth-public.exe.xyz/verifier/mcp`
(no tunnel: exe.dev's proxy terminates TLS), with a consent page and an
operator page that tells the person each round's steps
(`site/public/pilot.sh c claude`).

The client verifier (`verify/run-client.mjs`, `verify/charts/client-mcp.scxml`)
plays the MCP server and its authorization server; Claude is pointed at it as
a custom connector. Claude's backend must reach it over https from the
internet.

### Steps for the person

1. **Expose the verifier.** On a machine you control, run the client verifier
   with its listener on a local port, and a tunnel that gives it a public
   https name, for example `cloudflared tunnel --url http://localhost:8443`
   (prints `https://<random>.trycloudflare.com`) or `tailscale funnel 8443`.
   The tunnel terminates TLS: the verifier's listener needs a mode that serves
   plain HTTP behind it and builds its URLs from the public base (see the
   gaps below).
2. **Write the descriptor** `verify/targets/pilot-claude-mcp.xml`: role
   `mcp-client`, the public base as `<v:address purpose="public-base">`, the
   client's metadata document URL, and a manual client driver (the
   `client-driver` contract's commands become instructions to the person, as
   manual-sign-in does for sign-in).
3. **Connect Claude**: in Claude, add a custom connector with the URL the run
   prints (`https://<random>.trycloudflare.com/mcp`), press Connect, approve
   on the verifier's consent page (it says plainly it is a test), then ask
   Claude to call the verifier's test tool. The run prints each step.
4. **Remove the connector** when the run ends, and stop the tunnel.

### What phase C checks

- Discovery: the 401's `resource_metadata` followed (RFC 9728 5.1), then the
  authorization server metadata at the path MCP names; the `issuer` checked
  (RFC 8414 3.3: the verifier serves a second round with a wrong `issuer`);
  `code_challenge_methods_supported` required (MCP).
- Registration: Claude uses its metadata document's URL as `client_id` when
  `client_id_metadata_document_supported` is true (MCP).
- The authorization request: `response_type=code`, PKCE S256, `state`,
  `resource` equal to the MCP server's canonical URI (RFC 8707; MCP), the
  `redirect_uri` its document lists, scope from the challenge when given.
- The callback: an `iss` that is not the server's is refused (RFC 9207; the
  verifier sends one in a separate round); `state` checked.
- The token request: `resource` again, `code_verifier`, no client secret.
- Resource calls: the token in the `Authorization` header only; a 401 with
  `error="invalid_token"` leads to refresh, a 403 `insufficient_scope` to
  step-up with the union of scopes (MCP).
- Not observable through a tunnel: whether Claude validates the server's
  certificate (the tunnel's certificate is a real one); the jwt-bearer grant
  its document lists (only an enterprise identity setup would use it).
