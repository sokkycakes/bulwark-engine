#!/bin/sh
# Bulwark Live match traffic through PurrNet's relay (PurrLay): a bwlive-server
# matches a dedicated server and a headless client on duel, the host opens a
# PurrLay room for the match and the client joins it, and the game's packets
# go through the room. Punching is off, so without the room every game packet
# would go through bwlive-server's relay; the test checks that it carried
# almost nothing.
# Usage: purr_game.sh path/to/build path/to/bwlive-server <balancer-url>
#   e.g. purr_game.sh build services/live/target/release/bwlive-server http://127.0.0.1:8080
# The balancer is PurrNet's (https://purrtransport.purrservers.com) or a
# local PurrBalancer + PurrLay built from github.com/PurrNet/PurrLay.
# Needs FTEQCC (to build the test progs); skipped if unset.
set -e
BUILD="$(cd "$1" && pwd)"
LIVE="$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"
BALANCER="${3:?usage: purr_game.sh <build> <bwlive-server> <balancer-url>}"
HERE="$(cd "$(dirname "$0")" && pwd)"
if [ -z "$FTEQCC" ]; then
	echo "FTEQCC not set, skipping live test"
	exit 0
fi
OUT="$BUILD/purrgametest"
rm -rf "$OUT"
mkdir -p "$OUT/game/maps" "$OUT/client/game"
(cd "$HERE/../bots" && "$FTEQCC" -Tfte progs.src > "$OUT/qcc.log" 2>&1) || { cat "$OUT/qcc.log"; exit 1; }
mv "$HERE/../bots/progs.dat" "$OUT/game/progs.dat"
rm -f "$HERE/../bots/progs.lno"
cp "$HERE/../data/maps/botmap.bsp" "$OUT/game/maps/"
cp "$HERE/../data/hltest.wad" "$OUT/game/"
cp -r "$OUT/game/maps" "$OUT/game/hltest.wad" "$OUT/client/game/"
PORT=${LIVE_PORT:-27970}

"$LIVE" --bind 127.0.0.1:$PORT --http 127.0.0.1:$((PORT + 1)) > "$OUT/live.log" 2>&1 &
LIVEPID=$!
sleep 0.5
COMMON="+set live_punch 0 +set live_game stiletto +set live_match_delay 0 +set live_relay purr \
	+set live_purr_balancer $BALANCER +set live_purr_region ${PURR_REGION:-\"\"} +set live_purr_debug 1"
eval "exec \"$BUILD/bulwark-ded\" -basedir \"$OUT\" -game game +set name host $COMMON \
	+set live_hostcmd \"echo hosting\" +set live_onconnect \"live_queue duel 5\" +live_connect 127.0.0.1:$PORT \
	+maxplayers 4 +map botmap +in ${LIVE_WAIT_STATUS:-18} live_purr_status" \
	> "$OUT/host.log" 2>&1 &
HOSTPID=$!
sleep 2
eval "exec \"$BUILD/bulwark\" -headless -basedir \"$OUT/client\" -game game +set name guest $COMMON \
	+set live_onconnect \"live_queue duel 6\" +live_connect 127.0.0.1:$PORT +in ${LIVE_WAIT_STATUS:-16} live_purr_status" \
	> "$OUT/client.log" 2>&1 &
CLIENTPID=$!
sleep ${LIVE_WAIT:-20}
curl -s --noproxy 127.0.0.1 "http://127.0.0.1:$((PORT + 1))/" > "$OUT/status.json" || true
# headless clients don't stop on SIGTERM
kill -9 $CLIENTPID $HOSTPID $LIVEPID 2>/dev/null || true
wait 2>/dev/null || true

status=0
check() {
	if grep -q "$2" "$OUT/$1.log"; then
		echo "purr: $3: ok"
	else
		echo "purr: $3: FAIL (no \"$2\" in $OUT/$1.log)"
		status=1
	fi
}
check client "live: match on duel" "matched"
check host "purr: hosting room" "host opened the room"
check client "purr: joined room" "client joined the room"
check host "is in the room" "host heard the client through the room"
check client "the host answered through the relay" "client heard the host through the room"
check host "guest entered the game" "client reached the game"
RELAYED=$(sed -n 's/.*"relayed_bytes":\([0-9]*\).*/\1/p' "$OUT/status.json")
echo "purr: bwlive-server relayed ${RELAYED:-?} bytes"
if [ "${RELAYED:-999999}" -gt 20000 ]; then
	echo "purr: game traffic stayed off bwlive-server's relay: FAIL"
	status=1
fi
grep "frames in" "$OUT/host.log" "$OUT/client.log" || true
exit $status
