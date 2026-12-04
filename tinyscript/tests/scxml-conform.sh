#!/bin/sh
# Runs tinyactors-test's scenarios against scxml-conform on the adapter's datamodel, and passes when
# each scenario named after the driver passed (p1-state: hibernate, migrate, snapshot), then the
# adapter's own scenarios (tests/scxml-payloads.rb), each of which must pass. The runner has no
# filter by name, so it runs the whole suite, whose result is printed whole. Converting the
# scenarios needs uv (tinyactors-test/docs/driver.md).
set -eu
driver=$1
shift
log=$(mktemp)
trap 'rm -f "$log"' EXIT
status=0
ruby ../tinyactors-test/mise/tasks/run -- "$driver" --suite scenarios --datamodel tinyscript --kind binding \
    >"$log" 2>&1 || status=$?
cat "$log"
for scenario in "$@"; do
    if ! grep -qx "pass scenarios $scenario" "$log"; then
        echo "scxml-conform: scenario $scenario did not pass" >&2
        exit 1
    fi
done
[ "$#" -gt 0 ] || exit "$status"
ruby tests/scxml-payloads.rb "$driver" "$(dirname "$driver")"
