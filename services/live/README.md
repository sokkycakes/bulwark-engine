# Bulwark Live servers

Rendezvous, relay and matchmaking for Bulwark games. The spec is
[docs/spec/live.md](../../docs/spec/live.md).

- `core/`: rules shared by both forms (room codes, party rules, playlists,
  the matcher, the wire format).
- `server/`: `bwlive-server`, the standalone server.
- `stdb/`: the `bwlive` SpacetimeDB module.

## Standalone

    cargo build --release
    target/release/bwlive-server --bind 0.0.0.0:27950 --http 127.0.0.1:27951 \
        [--playlists playlists.json] [--max-players 4096] [--relay-kbps 64]

It uses one UDP port. The status page is JSON and should be kept on
localhost or behind a proxy. Without `--playlists` it serves Stiletto's
`duel` and `2v2` and the co-op mod's `campaign`, `firefight` and `horde`
(see "Game modes in the hopper" in docs/spec/live.md). Players run `live_connect host` in the game.

## SpacetimeDB

    cd stdb && ./publish.sh <database> [server]

The Linux client supports SpacetimeDB as the sole transport. For a local
SpacetimeDB instance, start a fresh database named stiletto-live and use
the following console settings.

    set live_game "stiletto"
    set live_stdb_url "http://127.0.0.1:3000"
    set live_stdb_db "stiletto-live"
    set live_server ""
    hub_enter na-west

For Maincloud use https://maincloud.spacetimedb.com. wss:// runs the
engine's own WebSocket code over a TLS stream from libcurl
(CURLOPT_CONNECT_ONLY), so any libcurl works, including ones built without
WebSocket support such as Ubuntu 24.04's. Run live_status and stdb_status to
check registration. The SpacetimeDB identity is kept per server
(stdb_identity.txt for Maincloud, stdb_identity_<host>.txt otherwise), and
two engines sharing a user folder share it, so give a second engine on the
same machine its own -userdir.

An empty live_server selects the SpacetimeDB transport. The module assigns
a player ID and delivers datagrams through the recipient's my_packets view.
Only peers in the same game and party, match or Hub room can exchange packets.
The module keeps the latest packet per directed pair until disconnect or
timeout and limits each sender to 512 packets per second. Every packet
invokes a reducer. Measure database usage and latency before scaling up.

To run the two-client integration test, use separate empty user directories
and a fresh local database. Start the following processes about 300 ms apart.

    stdbtest host /tmp/st-host "" http://127.0.0.1:3000 stiletto-live
    stdbtest guest /tmp/st-guest "" http://127.0.0.1:3000 stiletto-live

To check real engines, `tests/live/stdb_game.sh build <url> <db>` (needs
FTEQCC) runs a dedicated host and a headless client that are matched on
duel through the module and play over it. `stdbbench` measures round trips:
two copies paired by a room-code file on one machine, or with `queue` on two
machines, send probes to each other's game port through SpacetimeDB (or
through a bwlive-server when one is given) and print loss and RTT
percentiles.

Measured 2026-12-16 on one machine (local SpacetimeDB 2.19 standalone built
from source, 60 packets/s of 1200 bytes each way): median round trip 2.9 ms
(p95 4.5) through SpacetimeDB, 0.6 ms (p95 1.2) direct UDP after punching,
0.7 ms (p95 1.4) through bwlive-server's relay, no loss on any. That is the
module's own cost; over the internet each packet also crosses to the
database and back out, so expect about twice the one-way time to the
database on top of it.

For the optional UDP path, run bwlive-server --relay-only on a reachable
machine and set live_server to its host and port. The engine will use UDP
address reflection, hole punching and packet relay. Both players in a match
must use the same transport. The UDP mode trusts the relay ID reported by
the client and rejects IDs already held by other active players.
