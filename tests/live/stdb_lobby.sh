#!/bin/sh
# An online lobby made and joined before anything has connected to Bulwark
# Live (as from the title menu): both clients must connect on their own, the
# host's room code must become its Live party's, and the guest must get in.
# Usage: stdb_lobby.sh <build> <stdb-url> <database> <basedir> <gamedir>
set -e
B="$(cd "$1" && pwd)/bulwark"; URL="$2"; DB="$3"; BASE="$4"; GAME="$5"
OUT="$(mktemp -d)"
run() { d="$1"; shift; exec "$B" -headless -basedir "$BASE" -game "$GAME" -userdir "$OUT/$d" \
	+set live_server '""' +set live_stdb_url "$URL" +set live_stdb_db "$DB" +set name "$d" "$@" > "$OUT/$d.log" 2>&1; }
# another lobby port, so the guest can't find the host on this network
(run host +set lobby_port 27555 +lobby_create online) & H=$!
J=
trap 'kill -9 $H $J 2>/dev/null || true' EXIT
CODE=
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
	sleep 1
	CODE="$(sed -n 's/.*room code \([A-Z0-9]*\) (Bulwark Live).*/\1/p' "$OUT/host.log" | tail -1)"
	[ -n "$CODE" ] && break
done
[ -n "$CODE" ] || { echo "stdb lobby: FAIL, the host got no Live room code ($OUT/host.log)"; exit 1; }
(run guest +lobby_join "$CODE") & J=$!
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
	sleep 1
	grep -q "lobby: guest joined" "$OUT/host.log" && { echo "stdb lobby: ok"; exit 0; }
done
echo "stdb lobby: FAIL, the guest didn't get in ($OUT)"; exit 1
