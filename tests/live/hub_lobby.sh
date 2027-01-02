#!/bin/sh
# A LAN lobby started from the Hub, between two copies of the game running
# from one folder: the host's match must open a network port and more than the
# Hub's one player slot, the second copy must be "<name> (1)", and it must
# get into the match.
# Usage: hub_lobby.sh <build> <basedir> <gamedir>
set -e
B="$(cd "$1" && pwd)/bulwark"; BASE="$2"; GAME="$3"
OUT="$(mktemp -d)"
run() { l="$1"; shift; exec "$B" -headless -basedir "$BASE" -game "$GAME" -userdir "$OUT/user" \
	+set live_server '""' +set live_stdb_url '""' +set name twin +in 2 hub_enter "$@" > "$OUT/$l.log" 2>&1; }
(run host +in 6 "lobby_create lan" +in 14 lobby_start) & H=$!
sleep 1
(run guest +in 7 "lobby_join 127.0.0.1" +in 10 "lobby_ready 1") & J=$!
trap 'kill -9 $H $J 2>/dev/null || true' EXIT
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30; do
	sleep 1
	# after the lobby: the guest's own title and lounge print the same line
	grep -q "lobby: twin (1) joined" "$OUT/host.log" && grep -q "^twin (1) entered the game" "$OUT/host.log" &&
		{ echo "hub lobby: ok"; exit 0; }
done
echo "hub lobby: FAIL, the guest didn't get into the match ($OUT)"; exit 1
