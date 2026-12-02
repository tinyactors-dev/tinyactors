# The OAuth lab site on an exe.dev VM

The site (`site/server.mjs`) and the live test provider (`site/provider.mjs`)
run on an exe.dev VM, each as a systemd service. The VM's name below is
`ta-oauth-lab`; replace it with yours.

| URL | What | Service |
|---|---|---|
| `https://ta-oauth-lab.exe.xyz/` | the site: home, lab, claims, charts, tests, verifier | `oauth-lab-site` (port 8000) |
| `https://ta-oauth-lab.exe.xyz:8787/` | the provider, complete profile, fixture sign-in | `oauth-lab-provider` (port 8787, backend on 127.0.0.1:18787) |

Both are private: exe.dev's proxy lets only users with access to the VM
through, terminates TLS, and adds `X-ExeDev-UserID` and `X-ExeDev-Email`. The
owner-only pages (the pilot's findings, the verifier's runs) also require
those headers, so they stay closed if the site is ever made public. Do not
run `share set-public` for this VM.

## A fresh VM

Needs Ubuntu 24.04 with Node 24, Python 3, `openssl`, `curl` and outbound
network to GitHub releases and npm (exe.dev's default image has them).

The VM runs a git checkout of the pushed commit, never a copy of a working
tree: the claims are green only when their evidence was recorded at the
current source fingerprint, a hash of every source file, and a copy that keeps
a file the repository deleted has another fingerprint, so every claim on it
reads stale (it happened: decision 15's and 17's deleted files left the VM at 0
green).

```sh
git clone --filter=blob:none --sparse https://github.com/tinyactors-dev/tinyactors.git ~/tinyactors
git -C ~/tinyactors sparse-checkout set experiments/corpo-oauth
ln -s ~/tinyactors/experiments/corpo-oauth ~/corpo-oauth
cd ~/corpo-oauth
bash site/setup-vm.sh                       # PUBLIC_HOST defaults to $(hostname).exe.xyz
OWNER_EMAIL=you@example.com bash site/setup-vm.sh   # optional: owner pages require this email
```

`setup-vm.sh` runs, in order: `npm ci`; `install-tinyactors.sh` and
`install-sxml.sh` (the pinned CLIs into `.tools/`); the steps of
package.json's `build` script; `site/stage-lab.mjs` and
`scripts/stage-dashboard.py` (into `build/site-lab/`, `build/dashboard/`); the
verifier tests when `build/verify/` has no report (several minutes;
`SKIP_REPORTS=1` skips them); `client-credentials-test.mjs` and
`lab-world-test.mjs`; the data directories `~/site-data` (verifier runs) and
`~/provider-data` (the provider's SQLite database and `keys/`), mode 700 and
outside the project; the two systemd units; and a check, including
`site/provider-smoke.mjs` (a whole authorization code flow through the
fixture sign-in). It is safe to run again.

## Updating

```sh
cd ~/tinyactors && git fetch -q origin main && git reset -q --hard origin/main
cd ~/corpo-oauth && npm install && for c in profiles parameters compatibility contracts xstate; do node compile-$c.mjs; done
python3 fingerprint.py      # must equal the fingerprint the evidence was recorded at
```

Evidence (`evidence/`) is not in git: copy the directory from the machine
that ran `scripts/check.sh` at the same commit, or run it here. Then
`python3 build-progress.py`, `node site/stage-lab.mjs`,
`python3 scripts/stage-dashboard.py`, and restart the services. A pilot's
evidence about another company's service (`evidence/verify-pilot-*.xml`) goes
to the private VM only.

## Restart, logs, status

```sh
sudo systemctl restart oauth-lab-site oauth-lab-provider
sudo systemctl status oauth-lab-site oauth-lab-provider
journalctl -u oauth-lab-site -f
journalctl -u oauth-lab-provider -f
```

Both units have `Restart=always` and are enabled at boot. The provider takes
about 20 seconds to start (it compiles its charts).

After changing the project (charts, claims, tests): rebuild what the site
reads, then restart.

```sh
cd ~/corpo-oauth
export TINYACTORS_BIN=$PWD/.tools/tinyactors SXML_BIN=$PWD/.tools/sxml
npm run build                       # includes build-progress.py: the ledger the site reads
node site/stage-lab.mjs && python3 scripts/stage-dashboard.py
sudo systemctl restart oauth-lab-site oauth-lab-provider
```

The site reads the project's files on each request (cached by modification
time), so a rebuild shows without a restart except for the provider.

To wipe the provider's records and keys: stop it, remove `~/provider-data`,
start it (it makes new keys).

## What the services are

- **Where they listen.** `HOST=127.0.0.1,eth0` (site) and
  `LISTEN_HOST=127.0.0.1,eth0` (provider): loopback and the VM's own
  interface, whichever exe.dev's proxy connects to, not every interface.
- **Security headers.** Every page: a Content-Security-Policy with
  `frame-ancestors 'none'` (scripts from the site only; the lab alone may
  evaluate the charts' ECMAScript and compile WebAssembly), `nosniff`,
  `X-Frame-Options: DENY`, `Referrer-Policy: no-referrer`. Nothing is loaded
  from a third party (the lab's Google Fonts links are dropped when it is
  wrapped).
- **The provider** is `server.mjs`'s `startServer` in the `complete`
  profile with `PUBLIC_ORIGIN=https://<host>:8787`. Google's fixture refuses
  a non-loopback issuer, so `site/provider.mjs` supplies the trusted
  authentication processor (`docs/IO-PROCESSORS.md`): a page that signs in a
  test user (Alice or Bob) with one click. It is a test deployment: no real
  accounts, never for real use. Its keys are in `~/provider-data/keys`
  (mode 700).
- **Verifier runs** (`/verify/run/`, owner only) start
  `site/verifier/run-target.mjs` as a child process: one run at a time, at
  most 200 requests, the pilot's polite network, a descriptor written from
  what the target advertises, phase A only (no sign-in). Their files are in
  `~/site-data/runs/<id>/`. The runner refuses hosts that resolve to private,
  loopback or link-local addresses; `VERIFY_ALLOW_PRIVATE_HOSTS=1` lifts
  that for a local test only and is never set by the service.

## Developing locally

```sh
SITE_TRUST_LOCAL=1 PORT=8000 node site/server.mjs     # owner pages without exe.dev's headers
PUBLIC_ORIGIN=https://localhost:8443 PROVIDER_DATA=/tmp/provider node site/provider.mjs
```

## The public verifier host

A second VM, `ta-oauth-public`, is public: a test provider with an MCP server,
the client metadata documents and redirect URIs of the signed-in pilots, and
the MCP client verifier while a run is in progress. Its setup and the pilots'
steps are in `site/public/README.md`.
