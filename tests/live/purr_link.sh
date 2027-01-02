#!/bin/sh
# PurrNet account link end to end (docs/spec/purr-accounts.md), all local:
# PurrBackend (local identity: pk_pub_local / sk_local) + a SpacetimeDB
# standalone built with --features allow_loopback_http_for_tests (a normal
# build refuses HTTP to loopback) + bulwark-ded.
#   PURR_BACKEND_DIR=~/src/PurrBackend NODE=~/node24/bin/node \
#   STDB=~/src/SpacetimeDB/target/release/spacetimedb-standalone sh tests/live/purr_link.sh [build-dir]
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
BUILD=${1:-$ROOT/build}
: "${PURR_BACKEND_DIR:?clone of github.com/PurrNet/PurrBackend, after npm install}"
: "${STDB:?spacetimedb-standalone built with allow_loopback_http_for_tests}"
NODE=${NODE:-node}
T=$(mktemp -d)
PP=47691; SP=3091
P=http://127.0.0.1:$PP; B=http://127.0.0.1:$SP
C="curl --noproxy 127.0.0.1 -s"
cleanup() { kill $PURR_PID $STDB_PID 2>/dev/null || true; rm -rf "$T"; }
trap cleanup EXIT
fail() { echo "FAIL: $*"; exit 1; }

(cd "$PURR_BACKEND_DIR" && PORT=$PP PURR_BACKEND_DATA_DIR=$T/purr exec "$NODE" src/main.ts) > $T/purr.log 2>&1 &
PURR_PID=$!
openssl ecparam -name prime256v1 -genkey -noout -out $T/ec.pem 2>/dev/null
openssl pkcs8 -topk8 -nocrypt -in $T/ec.pem -out $T/priv.pem
openssl ec -in $T/priv.pem -pubout -out $T/pub.pem 2>/dev/null
"$STDB" start --listen-addr 127.0.0.1:$SP --data-dir $T/stdb --jwt-pub-key-path $T/pub.pem \
	--jwt-priv-key-path $T/priv.pem --non-interactive > $T/stdb.log 2>&1 &
STDB_PID=$!
for i in $(seq 40); do $C $P/health >/dev/null && $C -X POST $B/v1/identity >/dev/null && break; sleep 0.5; done

(cd "$ROOT/services/live/stdb" && cargo build -q --release --target wasm32-unknown-unknown)
WASM=$ROOT/services/live/stdb/target/wasm32-unknown-unknown/release/bwlive_stdb.wasm
j() { python3 -c "import sys,json;print(json.load(sys.stdin)['$1'])"; }
newtok() { $C -X POST $B/v1/identity | j token; }
OP=$(newtok)
$C -X PUT $B/v1/database/bwtest -H "Authorization: Bearer $OP" -H 'content-type: application/wasm' \
	--data-binary @"$WASM" | grep -q Success || fail publish
call() { $C -X POST "$B/v1/database/bwtest/call/$2" -H "Authorization: Bearer $1" -H 'content-type: application/json' -d "$3"; }
expect() { case "$1" in *"$2"*) echo "ok: $3" ;; *) fail "$3: got $1" ;; esac; }
signin() { $C -X POST $P/api/lobby/auth -H "authorization: Bearer pk_pub_local" \
	-d "{\"provider\":\"system-uuid\",\"credentials\":{\"deviceId\":\"$1\",\"displayName\":\"$2\"}}"; }
tk() { $C -X POST $P/api/player/ticket -H "authorization: Bearer pk_pub_local" -H "x-player-session: $1" | j ticket; }
rec() { $C "$P/api/server/players/$(python3 -c "import urllib.parse,sys;print(urllib.parse.quote(sys.argv[1],safe=''))" "$1")/data/server.stiletto_record" -H "authorization: Bearer sk_local"; }

A=$(newtok); Bt=$(newtok)
expect "$(call $A purr_configure '["'$P'","sk_local",""]')" "operators only" "players can't set the key"
expect "$(call $OP purr_check '[]')" 'configured\":false' "check before setup"
call $OP purr_configure '["'$P'","sk_wrong",""]' >/dev/null
expect "$(call $OP purr_check '[]')" 'key_ok\":false' "wrong key is reported"
call $OP purr_configure '["'$P'","sk_local",""]' >/dev/null
expect "$(call $OP purr_check '[]')" 'key_ok\":true' "right key is reported"
expect "$(call $A purr_link '["system-uuid:x","pt_abc"]')" "say hello first" "link needs hello"
call $A hello '["stiletto","Alice",0,"",[],[]]' >/dev/null
call $Bt hello '["stiletto","Bob",0,"",[],[]]' >/dev/null
RA=$(signin devAlice Alice); PA=$(echo "$RA" | j playerId); SA=$(echo "$RA" | j sessionToken)
RB=$(signin devBob Bob); PB=$(echo "$RB" | j playerId); SB=$(echo "$RB" | j sessionToken)
TA=$(tk $SA)
expect "$(call $A purr_link "[\"$PB\",\"$TA\"]")" "rejected the ticket" "a ticket can't claim someone else"
expect "$(call $A purr_link "[\"$PA\",\"$TA\"]")" 'linked\":true' "link"
expect "$(call $A purr_link "[\"$PA\",\"$TA\"]")" "rejected the ticket" "a ticket works once"
call $Bt purr_link "[\"$PB\",\"$(tk $SB)\"]" >/dev/null
expect "$(call $A card '[0]')" 'purr\":true' "card shows the link"
expect "$($C -X POST $B/v1/database/bwtest/sql -H "Authorization: Bearer $A" -d 'SELECT * FROM purr_config')" "no such table" "config is private"
expect "$($C -X PUT $P/api/player/data/server.stiletto_record -H "authorization: Bearer pk_pub_local" -H "x-player-session: $SA" -d '{"value":{}}')" server_only "players can't write their record"

# a recorded duel reaches PurrNet through the outbox
call $A party_create '[1,0,""]' >/dev/null; call $Bt party_create '[1,0,""]' >/dev/null
call $A queue '["duel",0]' >/dev/null; call $Bt queue '["duel",0]' >/dev/null
for i in $(seq 20); do S=$(call $A state '[]'); case "$S" in *'match\":{'*) break ;; esac; sleep 1; done
set -- $(echo "$S" | python3 -c 'import sys,json; s=json.loads(json.load(sys.stdin)[1]); m=s["match"]; print(m["id"], m["host"], s["id"], " ".join(str(x["id"]) for x in m["seats"]))')
M=$1; HOST=$2; ME=$3; S1=$4; S2=$5
HT=$A; [ "$HOST" = "$ME" ] || HT=$Bt
SEATS=$(python3 -c 'import json,sys;print(json.dumps(json.dumps([{"id":int(sys.argv[1]),"slot":0,"outcome":0,"hero":"juliet"},{"id":int(sys.argv[2]),"slot":0,"outcome":1,"hero":"vagrant"}])))' $S1 $S2)
call $HT set_report "[$M,1,2,false,$SEATS]" >/dev/null
sleep 4
expect "$(rec $PA)" '"sets":1' "Alice's set is on PurrNet"
expect "$(rec $PB)" '"sets":1' "Bob's set is on PurrNet"

# the same account on a new PC takes its record with it
A2=$(newtok); call $A2 hello '["stiletto","Alice",0,"",[],[]]' >/dev/null
expect "$(call $A2 purr_link "[\"$PA\",\"$(tk $(signin devAlice Alice | j sessionToken))\"]")" adopted "record adopted on a new PC"
expect "$(call $A2 card '[0]')" '"sets\":1' "new PC shows the record"
expect "$(call $A card '[0]')" 'purr\":false' "old PC is unlinked"

# the engine: sign in, link on connect, remember it
U=$T/ud; mkdir -p $U
run() { (sleep ${2:-6}; echo purr_state; echo quit) | env -u http_proxy -u HTTP_PROXY timeout 30 "$BUILD/bulwark-ded" -basedir "$ROOT/games" -userdir $U \
	+set name Carol +set purr_project_key pk_pub_local +set purr_auth_url $P +set purr_backend_url $P \
	+set live_stdb_url $B +set live_stdb_db bwtest $1 +stdb_connect 2>&1; }
expect "$(run +purr_signin)" 'status":"linked' "engine signs in and links"
expect "$(run '')" 'status":"linked' "engine remembers the link"
sed -i '1s/.*/deadbeefdeadbeefdeadbeefdeadbeefdeadbeefdeadbeef/' $U/base/purr_session.txt
expect "$(run '' 8)" 'status":"linked' "engine signs in again after the session ends"
echo "all PurrNet link tests passed"
