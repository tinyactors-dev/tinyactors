#!/bin/bash
# Set up the public verifier host (docs/PLAN.md, decision 13) on an exe.dev VM
# whose HTTP proxy is public (`share set-public <vm>`; only the proxy's port,
# 8000, is public). Run it from the project directory, as the VM's user, after
# the project and its node_modules and .tools are in place (see site/public/README.md):
#
#   cd ~/corpo-oauth && bash site/public/setup-public.sh
#
# It installs two systemd services that restart on failure and start on boot:
#   oauth-public-front     site/public/front.mjs on port 8000 (the public port)
#   oauth-public-provider  site/provider.mjs: the test provider, complete profile,
#                          fixture sign-in, issuer https://<host>; loopback only (18788 -> 18787)
# The pilot runs and the client verifier runs are started by hand
# (site/public/pilot.sh); they listen on loopback while they run.
set -euo pipefail

PROJECT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$PROJECT"
NODE=$(command -v node)
PUBLIC_HOST=${PUBLIC_HOST:-$(hostname).exe.xyz}
PROVIDER_DATA=${PROVIDER_DATA:-$HOME/public-provider-data}
export TINYACTORS_BIN="$PROJECT/.tools/tinyactors" SXML_BIN="$PROJECT/.tools/sxml"

echo "== Node $($NODE -v); project $PROJECT; public origin https://$PUBLIC_HOST"
case "$($NODE -v)" in v2[4-9]*|v[3-9]*) ;; *) echo "Node 24 or newer is required" >&2; exit 1;; esac
[ -d node_modules/@tinyactors/node ] || npm ci --no-audit --no-fund
[ -x .tools/tinyactors ] || sh install-tinyactors.sh
[ -x .tools/sxml ] || sh install-sxml.sh
mkdir -p "$PROVIDER_DATA/keys" "$HOME/pilot-data"
chmod 700 "$PROVIDER_DATA" "$PROVIDER_DATA/keys" "$HOME/pilot-data"

# exe.dev's /etc/hosts maps the VM's public name to its private address, where
# nothing serves 443. This host fetches its own public URLs (the provider reads
# the stand-in's client metadata document; the stand-in run and the proof
# client call the public origin), so the public name resolves here as it does
# on the internet: to the proxy's public address. The short name keeps the
# private one. (If exe.dev rewrites the file, run this script again.)
PUBLIC_IP=$(dig +short "$PUBLIC_HOST" @1.1.1.1 | grep -E '^[0-9.]+$' | tail -1)
if [ -n "$PUBLIC_IP" ] && ! grep -qE "^$PUBLIC_IP[[:space:]]+$PUBLIC_HOST\$" /etc/hosts; then
  sudo sed -i "s/^\([0-9.]*\)[[:space:]]\+$PUBLIC_HOST[[:space:]]\+\(.*\)$/\1 \2/" /etc/hosts
  echo "$PUBLIC_IP $PUBLIC_HOST" | sudo tee -a /etc/hosts >/dev/null
fi
getent hosts "$PUBLIC_HOST"

sudo tee /etc/systemd/system/oauth-public-front.service >/dev/null <<EOF
[Unit]
Description=Public verifier host front (site/public/front.mjs) on port 8000
After=network-online.target
Wants=network-online.target

[Service]
User=$USER
WorkingDirectory=$PROJECT
Environment=PUBLIC_ORIGIN=https://$PUBLIC_HOST
Environment=PORT=8000
Environment=LISTEN_HOST=0.0.0.0
ExecStart=$NODE site/public/front.mjs
Restart=always
RestartSec=3
NoNewPrivileges=true
PrivateTmp=true

[Install]
WantedBy=multi-user.target
EOF
sudo tee /etc/systemd/system/oauth-public-provider.service >/dev/null <<EOF
[Unit]
Description=Public test provider (site/provider.mjs, complete profile, fixture sign-in), loopback 18788
After=network-online.target
Wants=network-online.target

[Service]
User=$USER
WorkingDirectory=$PROJECT
Environment=PUBLIC_ORIGIN=https://$PUBLIC_HOST
Environment=PROVIDER_DATA=$PROVIDER_DATA
Environment=LISTEN_HOST=127.0.0.1
Environment=PORT=18788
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
sudo systemctl enable oauth-public-front.service oauth-public-provider.service
sudo systemctl restart oauth-public-front.service oauth-public-provider.service

echo "== Check"
for i in $(seq 60); do curl -fsS http://127.0.0.1:18788/.well-known/openid-configuration >/dev/null 2>&1 && break; sleep 2; done
curl -fsS -o /dev/null -w 'front / %{http_code}\n' http://127.0.0.1:8000/
curl -fsS -o /dev/null -w 'front /pilot/amp/client.json %{http_code}\n' http://127.0.0.1:8000/pilot/amp/client.json
curl -fsS -o /dev/null -w 'provider metadata %{http_code}\n' http://127.0.0.1:8000/.well-known/oauth-authorization-server
PUBLIC_ORIGIN=https://$PUBLIC_HOST node site/provider-smoke.mjs http://127.0.0.1:18788
echo "Public: https://$PUBLIC_HOST/"
