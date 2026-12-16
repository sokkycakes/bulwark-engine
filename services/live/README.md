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

For Maincloud use https://maincloud.spacetimedb.com and a libcurl build
with WebSocket support. Run live_status and stdb_status to check registration.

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

For the optional UDP path, run bwlive-server --relay-only on a reachable
machine and set live_server to its host and port. The engine will use UDP
address reflection, hole punching and packet relay. Both players in a match
must use the same transport. The UDP mode trusts the relay ID reported by
the client and rejects IDs already held by other active players.
