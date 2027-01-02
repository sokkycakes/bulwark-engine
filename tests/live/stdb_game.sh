#!/bin/sh
# Bulwark Live over SpacetimeDB only (no UDP relay): a dedicated server and a
# headless client register with the bwlive module, are matched on duel, and
# the client joins the host's game at "live:<host id>". Every game packet
# goes through the module's relay_send reducer and my_packets view.
# Usage: stdb_game.sh path/to/build <stdb-url> <database>
#   e.g. stdb_game.sh build http://127.0.0.1:3000 bwlive-test
# The database must run services/live/stdb (fresh, or with no one else in
# the duel queue). Needs FTEQCC (to build the test progs); skipped if unset.
# LIVE_EXTRA adds settings to both engines, e.g. "+set live_relay purr".
# LIVE_WAIT (default 25) is how long the game runs before the checks.
set -e
BUILD="$(cd "$1" && pwd)"
URL="${2:?usage: stdb_game.sh <build> <stdb-url> <database>}"
DB="${3:?usage: stdb_game.sh <build> <stdb-url> <database>}"
HERE="$(cd "$(dirname "$0")" && pwd)"
if [ -z "$FTEQCC" ]; then
	echo "FTEQCC not set, skipping live test"
	exit 0
fi
OUT="$BUILD/stdbgametest"
rm -rf "$OUT"
mkdir -p "$OUT/game/maps" "$OUT/client/game"
(cd "$HERE/../bots" && "$FTEQCC" -Tfte progs.src > "$OUT/qcc.log" 2>&1) || { cat "$OUT/qcc.log"; exit 1; }
mv "$HERE/../bots/progs.dat" "$OUT/game/progs.dat"
rm -f "$HERE/../bots/progs.lno"
cp "$HERE/../data/maps/botmap.bsp" "$OUT/game/maps/"
cp "$HERE/../data/hltest.wad" "$OUT/game/"
cp -r "$OUT/game/maps" "$OUT/game/hltest.wad" "$OUT/client/game/"

COMMON="+set live_game stiletto +set live_server \"\" +set live_stdb_url $URL +set live_stdb_db $DB +set live_match_delay 0 ${LIVE_EXTRA}"
# the host queues first, so it waited longest and hosts
eval "exec \"$BUILD/bulwark-ded\" -basedir \"$OUT\" -game game +set name host $COMMON \
	+set live_hostcmd \"echo hosting\" +set live_onconnect \"live_queue duel 5\" +live_connect +maxplayers 4 +map botmap" \
	> "$OUT/host.log" 2>&1 &
HOSTPID=$!
sleep 2
eval "exec \"$BUILD/bulwark\" -headless -basedir \"$OUT/client\" -game game +set name guest $COMMON \
	+set live_onconnect \"live_queue duel 6\" +live_connect" \
	> "$OUT/client.log" 2>&1 &
CLIENTPID=$!
sleep ${LIVE_WAIT:-25}
# headless clients don't stop on SIGTERM
kill -9 $CLIENTPID $HOSTPID 2>/dev/null || true
wait 2>/dev/null || true

status=0
check() {
	if grep -q "$2" "$OUT/$1.log"; then
		echo "stdb game: $3: ok"
	else
		echo "stdb game: $3: FAIL (no \"$2\" in $OUT/$1.log)"
		status=1
	fi
}
check host "stdb: connected to" "host reached SpacetimeDB"
check client "stdb: connected to" "client reached SpacetimeDB"
check client "live: match on duel" "matched"
check client "connecting to live:" "client follows the host"
check host "guest entered the game" "client reached the game"
exit $status
