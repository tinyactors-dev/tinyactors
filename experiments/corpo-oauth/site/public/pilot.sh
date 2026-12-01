#!/bin/bash
# The signed-in pilots on the public verifier host, one command each. Runs on
# the VM (ta-oauth-public), from anywhere; each run is a transient systemd unit,
# so it outlives the shell that started it.
#
#   pilot.sh b amp                   phase B against Amp: prints the operator page to open, then returns
#   pilot.sh b standin --person-bot  phase B against this host's own provider, the test user signing in by itself
#   pilot.sh c claude [--rounds a,b] phase C: the client verifier for Claude; prints the operator page
#   pilot.sh c auto                  phase C with the proof client instead of Claude
#   pilot.sh c lab                   phase C with this project's MCP client chart (the lab binding)
#   pilot.sh wait b|c                follow the run until it ends; prints its summary
#   pilot.sh log b|c                 the run's output so far
#   pilot.sh stop b|c                stop a run (its tokens are revoked on the way out for phase B)
#   pilot.sh evidence <target name>  the run's evidence file (evidence/verify-<name>.xml)
set -euo pipefail
PROJECT=$(cd "$(dirname "$0")/../.." && pwd)
NODE=$(command -v node)
ORIGIN=${PUBLIC_ORIGIN:-https://$(hostname).exe.xyz}
unit() { echo "oauth-pilot-$1"; }

start() { # phase, descriptor, args...
  local name; name=$(unit "$1"); shift
  sudo systemctl reset-failed "$name" >/dev/null 2>&1 || true
  if systemctl is-active --quiet "$name"; then echo "A run is in progress ($name); 'pilot.sh stop' it first." >&2; exit 1; fi
  local since; since=$(date '+%Y-%m-%d %H:%M:%S')
  sudo systemd-run --quiet --unit="$name" --uid="$USER" --working-directory="$PROJECT" --property=NoNewPrivileges=yes \
    --setenv=PUBLIC_ORIGIN="$ORIGIN" --setenv=TINYACTORS_BIN="$PROJECT/.tools/tinyactors" --setenv=SXML_BIN="$PROJECT/.tools/sxml" \
    --setenv=HOME="$HOME" "$NODE" "$@"
  for _ in $(seq 120); do
    if journalctl -u "$name" --since "$since" -o cat --no-pager 2>/dev/null | grep -q 'OPERATOR PAGE\|MCP server for this run'; then break; fi
    systemctl is-active --quiet "$name" || break
    sleep 1
  done
  journalctl -u "$name" --since "$since" -o cat --no-pager | grep -v '^$' | tail -5
}

case "${1:-}" in
  b)
    case "${2:-}" in amp|standin) ;; *) echo "pilot.sh b amp|standin [--person-bot]" >&2; exit 2;; esac
    start b site/public/signed-in.mjs "site/public/targets/pilot-$2-signed-in.xml" "${@:3}";;
  c)
    case "${2:-}" in
      claude) start c site/public/client-run.mjs site/public/targets/pilot-claude-mcp.xml --driver manual "${@:3}";;
      auto) start c site/public/client-run.mjs site/public/targets/pilot-verifier-auto.xml --driver auto "${@:3}";;
      lab) start c site/public/client-run.mjs site/public/targets/pilot-lab-mcp.xml --driver lab "${@:3}";;
      *) echo "pilot.sh c claude|auto|lab [--rounds a,b]" >&2; exit 2;;
    esac;;
  wait)
    name=$(unit "${2:?b or c}")
    while systemctl is-active --quiet "$name"; do sleep 5; done
    journalctl -u "$name" -o cat --no-pager -n 400 | grep -v '^$' | tail -80;;
  log) journalctl -u "$(unit "${2:?b or c}")" -o cat --no-pager -n 400 | grep -v '^$' | tail -120;;
  stop) sudo systemctl kill --signal=SIGINT "$(unit "${2:?b or c}")" || true;;
  evidence) cat "$PROJECT/evidence/verify-${2:?target name}.xml";;
  *) sed -n '2,14p' "$0"; exit 2;;
esac
