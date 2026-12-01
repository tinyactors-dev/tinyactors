#!/bin/bash
# Set up the OAuth lab's site and live provider on a fresh exe.dev VM (Ubuntu 24.04,
# Node 24, user exedev). Run it from the project directory, as the VM's user:
#
#   cd ~/corpo-oauth && bash site/setup-vm.sh
#
# It installs the dependencies and the pinned CLIs, builds, stages the lab and
# the dashboard, makes the verifier's reports when there are none, proves the
# setup with two tests, and installs two systemd services that restart on
# failure and start on boot. Safe to run again. Environment it reads:
#   PUBLIC_HOST     the VM's public name (default: <hostname>.exe.xyz)
#   OWNER_EMAIL     optional: owner-only pages also require this exe.dev email
#   SKIP_REPORTS=1  do not run the verifier tests even when no report exists
set -euo pipefail

PROJECT=$(cd "$(dirname "$0")/.." && pwd)
cd "$PROJECT"
NODE=$(command -v node)
PUBLIC_HOST=${PUBLIC_HOST:-$(hostname).exe.xyz}
SITE_DATA=${SITE_DATA:-$HOME/site-data}
PROVIDER_DATA=${PROVIDER_DATA:-$HOME/provider-data}
export TINYACTORS_BIN="$PROJECT/.tools/tinyactors" SXML_BIN="$PROJECT/.tools/sxml"
step() { printf '\n== %s\n' "$*"; }

step "Node $($NODE -v) at $NODE; project $PROJECT; public host $PUBLIC_HOST"
case "$($NODE -v)" in v2[4-9]*|v[3-9]*) ;; *) echo "Node 24 or newer is required" >&2; exit 1;; esac

step "Dependencies"
npm ci --no-audit --no-fund
[ -x .tools/tinyactors ] || sh install-tinyactors.sh
[ -x .tools/sxml ] || sh install-sxml.sh
.tools/tinyactors version
.tools/sxml version 2>/dev/null || true

step "Build (package.json's build script)"
node compile-profiles.mjs
node compile-parameters.mjs
node compile-compatibility.mjs
node compile-contracts.mjs
node compile-xstate.mjs
python3 build-progress.py

step "Stage the lab and the dashboard"
# site/stage-lab.mjs, not scripts/stage-lab.py: that one refuses charts that
# hold "</script" (four do now); see the head of site/stage-lab.mjs.
node site/stage-lab.mjs
python3 scripts/stage-dashboard.py

if [ "${SKIP_REPORTS:-0}" != 1 ] && ! ls build/verify/*.html >/dev/null 2>&1; then
  step "The verifier's reports (none yet): verifier tests"
  for test in verify-server-test.mjs verify-server-complete-test.mjs verify-client-test.mjs verify-client-mcp-test.mjs verify-client-native-test.mjs verify-client-rp-test.mjs; do
    node "$test" || echo "WARNING: $test failed; its reports may be missing" >&2
  done
fi

step "Prove the setup"
node client-credentials-test.mjs
node lab-world-test.mjs

step "Data directories (mode 700, outside the project)"
mkdir -p "$SITE_DATA/runs" "$PROVIDER_DATA/keys"
chmod 700 "$SITE_DATA" "$SITE_DATA/runs" "$PROVIDER_DATA" "$PROVIDER_DATA/keys"

step "systemd services"
sudo tee /etc/systemd/system/oauth-lab-site.service >/dev/null <<EOF
[Unit]
Description=OAuth lab site (site/server.mjs) on port 8000
After=network-online.target
Wants=network-online.target

[Service]
User=$USER
WorkingDirectory=$PROJECT
Environment=HOST=127.0.0.1,eth0
Environment=PORT=8000
Environment=SITE_DATA=$SITE_DATA
Environment=PROVIDER_ORIGIN=https://$PUBLIC_HOST:8787
Environment=PROVIDER_BACKEND=http://127.0.0.1:18787
Environment=OWNER_EMAIL=${OWNER_EMAIL:-}
Environment=TINYACTORS_BIN=$TINYACTORS_BIN
Environment=SXML_BIN=$SXML_BIN
ExecStart=$NODE site/server.mjs
Restart=always
RestartSec=3
NoNewPrivileges=true
PrivateTmp=true

[Install]
WantedBy=multi-user.target
EOF
sudo tee /etc/systemd/system/oauth-lab-provider.service >/dev/null <<EOF
[Unit]
Description=OAuth lab live provider (site/provider.mjs, complete profile, fixture sign-in) on port 8787
After=network-online.target
Wants=network-online.target

[Service]
User=$USER
WorkingDirectory=$PROJECT
Environment=PUBLIC_ORIGIN=https://$PUBLIC_HOST:8787
Environment=PROVIDER_DATA=$PROVIDER_DATA
Environment=LISTEN_HOST=127.0.0.1,eth0
Environment=PORT=8787
Environment=BACKEND_PORT=18787
Environment=TINYACTORS_BIN=$TINYACTORS_BIN
Environment=SXML_BIN=$SXML_BIN
ExecStart=$NODE site/provider.mjs
Restart=always
RestartSec=5
TimeoutStartSec=120
NoNewPrivileges=true
PrivateTmp=true

[Install]
WantedBy=multi-user.target
EOF
sudo systemctl daemon-reload
sudo systemctl enable oauth-lab-site.service oauth-lab-provider.service
sudo systemctl restart oauth-lab-site.service oauth-lab-provider.service

step "Check"
for i in $(seq 60); do curl -fsS http://127.0.0.1:8787/.well-known/openid-configuration -H "Host: $PUBLIC_HOST:8787" >/dev/null 2>&1 && break; sleep 2; done
curl -fsS -o /dev/null -w 'site / %{http_code}\n' http://127.0.0.1:8000/
curl -fsS -o /dev/null -w 'site /provider/ %{http_code}\n' http://127.0.0.1:8000/provider/
PUBLIC_ORIGIN=https://$PUBLIC_HOST:8787 node site/provider-smoke.mjs http://127.0.0.1:8787
echo
echo "Site:     https://$PUBLIC_HOST/"
echo "Provider: https://$PUBLIC_HOST:8787/.well-known/openid-configuration"
