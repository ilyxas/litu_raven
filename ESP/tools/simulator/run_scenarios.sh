#!/bin/sh
# Runs every simulator scenario against a fresh host MC, then stops the MC
# with SIGINT and verifies it exits cleanly.
# Usage: run_scenarios.sh <host_mc-build-dir> <simulator-build-dir> [port]
set -u
MC_DIR=${1:?host_mc build dir}
SIM_DIR=${2:?simulator build dir}
PORT=${3:-18080}
LOG=$(mktemp)
"$MC_DIR/raven_host_mc" --port "$PORT" >"$LOG" 2>&1 &
MC_PID=$!
trap 'kill -INT $MC_PID 2>/dev/null' EXIT
# Wait for the listener.
i=0
while ! grep -q "listening" "$LOG" 2>/dev/null; do
    i=$((i + 1))
    if [ $i -gt 100 ] || ! kill -0 $MC_PID 2>/dev/null; then
        echo "host MC failed to start"; cat "$LOG"; exit 1
    fi
    sleep 0.1
done
FAILED=0
for scenario in happy repeat-hello second-client bad-framing unknown-type mid-packet-drop happy; do
    echo "=== scenario: $scenario ==="
    if ! "$SIM_DIR/raven_simulator" --port "$PORT" --scenario "$scenario"; then
        FAILED=1
    fi
    sleep 0.3
done
kill -INT $MC_PID
wait $MC_PID
MC_EXIT=$?
trap - EXIT
echo "=== host MC log ==="
cat "$LOG"
rm -f "$LOG"
if [ $MC_EXIT -ne 0 ]; then
    echo "host MC did not stop cleanly (exit $MC_EXIT)"
    FAILED=1
fi
if [ $FAILED -ne 0 ]; then
    echo "SCENARIOS FAILED"
    exit 1
fi
echo "ALL SCENARIOS PASSED"
