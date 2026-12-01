#!/bin/sh
# Phase 1 end-to-end test: real bwlive-server --relay-only + SpacetimeDB
# v1.json.spacetimedb test double + two stdbtest clients (bwnet).
set -e
TESTBIN="${1:?usage: stdb_hub.sh <stdbtest-bin> <bwlive-server-bin>}"
RELAYBIN="${2:?usage: stdb_hub.sh <stdbtest-bin> <bwlive-server-bin>}"
DIR="$(cd "$(dirname "$0")" && pwd)"
TMP="$(mktemp -d)"

RELAY_PORT=29751
STDB_PORT=29752
PIDS=""

cleanup() {
    for p in $PIDS; do
        kill "$p" 2>/dev/null || true
    done
    rm -rf "$TMP"
}
trap cleanup EXIT

"$RELAYBIN" --relay-only --bind "127.0.0.1:$RELAY_PORT" >"$TMP/relay.log" 2>&1 &
PIDS="$PIDS $!"
python3 "$DIR/stdb_mock.py" "$STDB_PORT" "127.0.0.1:$RELAY_PORT" >"$TMP/stdb.log" 2>&1 &
PIDS="$PIDS $!"

# Wait for stdb_mock to bind its listening socket
for _ in $(seq 1 40); do
    grep -q "stdb_mock listening" "$TMP/stdb.log" && break
    sleep 0.1
done

mkdir -p "$TMP/u1" "$TMP/u2"
"$TESTBIN" host  "$TMP/u1" "127.0.0.1:$RELAY_PORT" "http://127.0.0.1:$STDB_PORT" >"$TMP/host.log" 2>&1 &
H_PID=$!
"$TESTBIN" guest "$TMP/u2" "127.0.0.1:$RELAY_PORT" "http://127.0.0.1:$STDB_PORT" >"$TMP/guest.log" 2>&1 &
G_PID=$!

RC=0
wait "$H_PID" || RC=1
wait "$G_PID" || RC=1

echo "=== host ==="
cat "$TMP/host.log"
echo "=== guest ==="
cat "$TMP/guest.log"
if [ "$RC" -ne 0 ]; then
    echo "=== stdb_mock ==="
    cat "$TMP/stdb.log"
    echo "=== relay ==="
    cat "$TMP/relay.log"
    exit "$RC"
fi
