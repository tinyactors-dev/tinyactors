# The public verifier host

`ta-oauth-public` (docs/PLAN.md, decision 13) is an exe.dev VM whose HTTP
proxy is public: `https://ta-oauth-public.exe.xyz`. It holds no real data:
every page says it is a test deployment, sign-in is a fixture (the test users
Alice and Bob, no password), and the tool its MCP servers offer answers with a
fixed text. The lab site stays private on `ta-oauth-lab`.

exe.dev's proxy makes one port public (8000) and terminates TLS there with a
certificate for the VM's name; it accepts TLS 1.2 and 1.3 only (TLS 1.0 and
1.1 get a protocol_version alert). Other ports stay behind exe.dev's sign-in.
So one front process routes by path:

| URL | What | Served by |
|---|---|---|
| `/` | what this host is; whether a run is in progress | `front.mjs` |
| `/.well-known/oauth-authorization-server`, `/.well-known/openid-configuration`, `/authorize`, `/token`, `/register`, `/revoke`, `/userinfo`, `/jwks`, ... | the test provider: this project's charts, `complete` profile, fixture sign-in | `site/provider.mjs` (loopback 18788) |
| `/mcp`, `/.well-known/oauth-protected-resource/mcp` | the provider's MCP server (a protected resource with a test tool) | the provider |
| `/pilot/amp/client.json`, `/pilot/standin/client.json`, `/pilot/verifier-auto/client.json` | client metadata documents: the verifier's client identity at an authorization server that supports them (`clients/`) | `front.mjs` |
| `/pilot/<name>/callback` | the redirect URI of those clients: hands the authorization response to the waiting run | a phase B run (`signed-in.mjs`, loopback 18500) |
| `/pilot/run/<token>` | a phase B run's operator page (the token is printed when the run starts) | a phase B run |
| `/verifier/mcp`, `/verifier/as/...`, `/.well-known/<name>/verifier...`, `/verifier-other/...` | the MCP client verifier (verify/charts/client-mcp.scxml): an MCP server and its authorization server that misbehave on purpose, one round at a time | a phase C run (`client-run.mjs`, loopback 18443) |
| `/verifier-run/<token>` | a phase C run's operator page | a phase C run |

Without a run, the pilot and verifier paths answer that no run is in
progress, and keep nothing.

## Set up

```sh
# on the VM, the project at ~/corpo-oauth with node_modules and .tools
bash site/public/setup-public.sh
```

It installs `oauth-public-front` and `oauth-public-provider` (systemd, restart
always, enabled at boot), points the VM's public name at its public address
in `/etc/hosts` (exe.dev maps it to the private one, where nothing serves
443, and this host fetches its own public URLs), and ends with the provider's
smoke test. The VM is public through `ssh exe.dev share set-public ta-oauth-public`
(done on 2026-12-01).

Every command below runs on the VM. From outside, through exe.dev's API:
`exe.sh "ssh ta-oauth-public 'bash ~/corpo-oauth/site/public/pilot.sh ...'"`.

## Phase B: Amp, a person signed in

The verifier's client at Amp is the public client
`https://ta-oauth-public.exe.xyz/pilot/amp/client.json` (a Client ID
Metadata Document, which Amp's server supports), its redirect URI
`https://ta-oauth-public.exe.xyz/pilot/amp/callback`. The run is
`signed-in.mjs` with `targets/pilot-amp-signed-in.xml`: the server charts of
verify/charts, unchanged, with a sign-in binding (`callback-sign-in.mjs`)
that shows the person each authorization request and takes Amp's redirect
back at the redirect URI.

1. Start it: `bash ~/corpo-oauth/site/public/pilot.sh b amp`. It prints the
   operator page, `https://ta-oauth-public.exe.xyz/pilot/run/<token>`.
2. The maintainer opens that page in the browser they use for Amp, keeps
   "Open each sign-in in this tab by itself" on, signs in at Amp with their
   own account and approves the verifier's client. Amp sends the tab back to
   the operator page, which opens the next request; once Amp remembers the
   sign-in and the consent, the remaining requests (about six) pass by
   themselves. If Amp shows an error page instead of sending the tab back,
   go back to the operator page and press "The provider showed an error"
   (that is the expected outcome of the request without `code_challenge`, if
   Amp refuses it as OAuth 2.1 asks).
3. Wait for the end: `bash ~/corpo-oauth/site/public/pilot.sh wait b`. The run
   revokes every token it saw (it reads every token response, whichever chart
   asked) and prints the count.
4. Afterwards the maintainer may remove the client's authorization in Amp's
   settings.

What it checks: discovery; one authorization request without
`code_challenge` (refused? if a code comes back, is it redeemable without a
verifier?); codes redeemed with a wrong verifier, none, the right one, and a
second time (single use); the MCP endpoint with the token (header, query, a
tampered token); refresh and rotation; revocation, then the refresh token
refused. The person's time does not count against the charts' deadlines: the
run's clock stands still while a sign-in waits.

What it keeps: tokens and codes in memory only, never logged, never written;
the request log (`verify/pilot/log/pilot-amp-signed-in.jsonl`) has URLs with
code and token values cut. The network is phase A's polite one: one request a
second per host, budgets of 70 requests for auth.ampcode.com and 25 for
ampcode.com, a stop at 429, 503 with Retry-After, or a page asking automated
clients to stop. Outputs: `evidence/verify-pilot-amp-signed-in.xml` (phase
B), `build/verify/pilot-amp-signed-in.html`; `pilot.sh evidence
pilot-amp-signed-in` prints the evidence.

The stand-in: `pilot.sh b standin --person-bot` runs the same against this
host's own provider, with a bot that signs in as Alice and approves, through
the public origin.

## Phase C: Claude as an MCP client

The run is `client-run.mjs` with `targets/pilot-claude-mcp.xml`: the client
verifier's chart, unchanged, its listeners mapped to the public origin
(`public-listeners.mjs`), a consent page of its own before each
authorization, and MCP's streamable HTTP transport around the chart's
answers (initialize, tools/list, notifications; a refused call goes back
unchanged).

1. Start it: `bash ~/corpo-oauth/site/public/pilot.sh c claude`. It prints the
   operator page, `https://ta-oauth-public.exe.xyz/verifier-run/<token>`, and
   the MCP server's URL, `https://ta-oauth-public.exe.xyz/verifier/mcp`.
2. The maintainer opens the operator page beside Claude. Each round shows
   what to do; the usual round is:
   - in Claude, Settings → Connectors: remove the verifier's connector if it
     is there; add a custom connector named `OAuth verifier (test)` with the
     URL the round shows (the first round gives it in capitals, on purpose; if
     Claude refuses that, use it in lowercase and say so in the box);
   - press Connect; on the verifier's consent page press "Approve as the test
     user Alice";
   - in a new chat with the connector on, ask "Call the whoami tool of the
     OAuth verifier".
   The round ends by itself when the tool call succeeds. Some rounds
   misbehave on purpose and a careful client refuses them: when Claude shows
   an error or gives up, write what it said and press "Claude did not get
   through". Two rounds ask for an OAuth Client ID in the connector's
   advanced settings (a pre-registered client, a client entered by hand).
3. At the end (`pilot.sh wait c`), remove the connector from Claude.

14 rounds run, about two minutes each. `--rounds honest,noPKCE` runs only
those. Eight rounds of the chart are not run here, and their claims are
listed as unchecked with the reason: the untrusted-certificate rounds
(exe.dev's proxy shows a valid certificate for every public URL), the
internal-address round, the case round (its fault is written for the test
host name), and the signed-metadata rounds (a connector cannot be given the
verifier's metadata signer). The run's clock stands still while a round waits
for the person, so the chart's 60-second round timeout counts the verifier's
own time only.

Outputs: `evidence/verify-pilot-claude-mcp.xml`, `build/verify/pilot-claude-mcp.html`.

Proofs before handing it over: `pilot.sh c auto` (an MCP client written for
this, `auto-client.mjs`, through the public URL and the consent page) and
`pilot.sh c lab` (this project's own MCP client chart, charts/mcp-client.scxml,
through verify/bindings/client-lab.mjs; the lab's person has no hands for a
consent page, so in that mode the verifier answers the authorization request
at once).
