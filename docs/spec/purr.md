# PurrNet's relay as a Live match transport

`src/net/purr.c` carries a Bulwark Live match's game traffic through
PurrNet's hosted relay (PurrLay) over UDP. Matchmaking, parties, the Hub and
lobbies don't change: they stay on SpacetimeDB or a bwlive server. Only the
packets between a match's host and its guests go through the relay.

This was written from the MIT sources of PurrLay (github.com/PurrNet/PurrLay,
checked at a5d0b82) and the LiteNetLib copy that PurrLay and PurrNet ship
(PurrNet 1.28.0-beta.20). No code was copied from either one.

## Settings

| cvar | default | meaning |
| --- | --- | --- |
| `live_relay` | `""` | `purr` turns it on. Empty keeps the usual path. |
| `live_purr_balancer` | `https://purrtransport.purrservers.com` | The balancer that lists relays and hands out rooms. |
| `live_purr_region` | `""` | The host's relay region, such as `nj-us`, `ca-us` or `germany`. Empty picks the nearest. |
| `purr_project_key` | the Stiletto project's `pk_pub_` key | The project's public key, sent as the `project_key` header. Empty uses PurrNet's shared test relay. PurrNet sign-in (`purr_auth.c`) reads the same cvar, and both define the default as `PURR_DEFAULT_PROJECT_KEY`. |
| `live_purr_debug` | `0` | Prints each connection step. |

`live_purr_status` shows the room, the relay, the RTT to the relay and, on a
host, its guests.

## Rooms

When Live makes a match (`on_match`), both sides name the room the same way:
`bulwark-<match id, 16 hex digits>-<host id>`.

- The host calls `GET /servers`. If `live_purr_region` is empty, it then
  calls `GET <apiEndpoint>/ping` on every relay and takes the first one to
  answer (if none answers within 4 s, it doesn't use PurrNet for that match). Then it calls `GET /allocate_ws` with the headers `region` and
  `name`. The answer is `{secret, udpPortV2, host?}`, and the secret is the
  room's host secret. When `host` is empty, the relay is that region's
  `host` from `/servers`.
- A guest calls `GET /join` with the header `name`. It gets the client secret,
  `host` and `udpPortV2`. It tries again every second for 30 seconds, because
  the host's room may not exist yet.

## LiteNetLib, as used here

Every packet starts with one byte: bits 0 to 4 are the packet type, bits 5
and 6 the connection number, and bit 7 marks a fragment. Numbers are little
endian.

- **ConnectRequest (6):** protocol id 13 (i32), connect time (i64 .NET ticks,
  bits 61 and 62 clear, so none of PurrLay's LiteNetLib extensions are
  offered), peer id 0 (i32), address length 16, the relay's address as a
  .NET SocketAddress, then the key as a NetDataWriter string (u16 length + 1,
  then "PurrNet"). It is sent every 0.5 s, up to 10 times.
- **ConnectAccept (7):** 15 bytes: the connect time, the connection number
  (used on every later packet) and the flags.
- **Unreliable (0):** a header byte, then the payload.
- **Channeled (1) / ReliableMerged (2):** a header byte, a sequence (u16), and
  the channel id. This client uses channel id 2 only (channel 0,
  ReliableOrdered), with the stock 64-packet window. ReliableMerged packs
  several messages under one sequence, each as [u16 length][bytes].
- **Ack (3):** a header byte, the window start (u16), the channel id, a
  64-bit map (bit `seq % 64`), and one byte counting recovered packets
  (always 0 from us). 13 bytes in all.
- **Merged (13):** several whole packets, each as [u16 length][packet].
- **Ping (4) / Pong (5):** [seq u16] / [seq u16][i64 ticks]. We answer the
  relay's pings and ping once a second ourselves.
- **MtuCheck (10):** sent back unchanged as MtuOk (11).
- **Disconnect (8), PeerNotFound (15), InvalidProtocol (16):** end the room.

## PurrLay framing

- **Room name:** with a project key, the balancer answers with its own name for
  the room, `p:<project id>:<our name>`, in `roomName`. Sign-in must use that
  name, as PurrNet's own client does (`RelayNameOf`). Without a key, it is our
  name.
- **Sign-in:** the first message on the reliable channel is JSON:
  `{"roomName", "clientSecret", "nat": false, "webRtcP2P": false, "build"}`.
  The host secret makes us the host. The answer is `3` (authenticated) or `4`
  (refused).
- **Host to relay:** `[1][i32 connection][u8 delivery][frame]` sends to one
  guest (delivery 4 = unreliable), and `[0]` is a keepalive, sent every 2 s.
  The relay lets a guest take over a room whose host stays quiet.
- **Relay to host:** `[0][i32]` a guest joined, `[1][i32]` a guest left,
  `[2][i32 connection][frame]` a guest's frame.
- **Guest to relay:** `[u8 delivery][frame]`.
- **Relay to guest:** before sign-in, `[3]` or `[4]`. After it, only the
  host's frames.

## Our frames

`[u8 kind][u32 sender's Live id]`, then:

- `1` data: `[src vport][dst vport][packet]`
- `2` a piece of a split packet: `[u16 id][u8 part][u8 count][chunk]`
- `3` hello: nothing more

The relay drops an unreliable packet that is bigger than the MTU, and
LiteNetLib starts from an MTU of 1024. So a frame is never over 1000 bytes.
A bigger Live packet (up to `NET_MAX_PACKET`, 1400) is split into pieces.
If one piece is lost, the whole packet is lost, as with IP fragments.

The host learns a guest's connection from that guest's frames. The guest
sends hello once a second until the host answers, and again whenever the
host has been quiet for a second. The host answers every hello.

## Falling back

`Purr_Send` carries a packet only while the other side has been heard
through the room in the last 3 seconds. Otherwise `send_peer` sends it the
usual way, through SpacetimeDB, the bwlive relay or a punched path. Packets
that come in the usual way still arrive. So a room that doesn't open, or
that breaks partway through, slows the match but doesn't stop it.

## Tests

- `tests/live/purr_game.sh build services/live/target/release/bwlive-server <balancer>`
  runs a bwlive-server with punching off, a dedicated host and a headless
  guest. It checks that both reach the room, that the guest reaches the game,
  and that bwlive-server's relay carried almost nothing. It passes against a
  local PurrBalancer + PurrLay built from source.
- Set `LIVE_RELAY=purr` (and optionally `LIVE_PURR_BALANCER`) for
  `stdbbench … queue` to measure a match's RTT through the room.

Measured on one machine, 2027-01-02, local PurrLay, 60 pps × 1200 B (each
packet split in two): median RTT 2.0 ms (p95 2.7), 0% loss. At 200 pps ×
600 B: 1.9 ms, 0% loss. Direct UDP on the same machine: 0.6 ms. Over the
internet, the relay's distance from both players adds to that.

## Known gaps

- Anyone who knows the room name can join the room with `/join`. The name
  comes from the match id, which only the match's players are told. A
  stranger in the room can send frames that claim a Live id, but the host
  only routes to ids it has heard.
- The nearest region is whichever relay answers `/ping` first, counted in
  whole frames, so two close regions can tie.
- IPv4 only.
