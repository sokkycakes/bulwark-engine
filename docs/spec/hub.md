# Stiletto Online Hub

An MMO / fighting-game avatar lounge (BBTag / DBFZ angled top-down camera,
Deadlock Hideout-style transition into first-person hero sparring) backed by
the `bwlive` SpacetimeDB module (`services/live/stdb`) and
`bwlive-server --relay-only` for UDP RTT probes, NAT hole-punching and
match packet relaying.

## Entry & Flow

- **Title menu (`title-menu-v2.xml`)**: **Online Hub** replaces the static 2D
  `online.xml` menu and loads the local open-top diorama map `hub_lounge`
  (`g_gametype hub`).
- **Offline / unconfigured fallback**: If `live_stdb_url` or `live_server` is
  not configured or unreachable, the Hub still loads `hub_lounge` locally in
  solo mode so players can walk around, spar, open the Quick Menu, and browse
  LAN / master dedicated servers.
- **Return loop**: Finishing a Quick Play or Cabinet set, closing a Private
  Room lobby, or disconnecting from a Nearby Dedicated Server returns the
  player directly to their active Hub shard.

## Camera & Sparring Pit

- **Avatar Lounge Mode**: Elevated angled top-down diorama camera with
  camera-relative `WASD` / left-stick movement and `Q`/`E` or right-stick yaw
  orbit around the avatar (`cg_heroModel` + player colors + `[TAG]` nameplate).
- **Sparring Pit (`trigger_hub_sparring`)**: Stepping across the pit boundary
  smoothly transitions into first-person Stiletto hero gameplay; leaving
  transitions back to top-down avatar mode.
- **MMO Channel Sparring**: Players in the same Hub shard who enter the
  Sparring Pit sync positions, weapon attacks, and hits through SpacetimeDB
  (`hub_move`, `hub_spar_attack`, `hub_spar_hit`, `hub_spar_respawn`) while
  Quick Play matchmaking continues searching in the background.

## World Zones & 2D Quick Menu

The **Hub Menu** (`Tab` / `View`, `layout/web/hub-menu.xml`) is a toolbar along
the bottom of the lounge with a pop-up per button (Duel, Cabinets, Servers,
Private, Club, Chat, Card, Emotes, Warp, Menu), a chat panel with d-pad quick
chat, and an on-screen keyboard for text. One layout serves every input: the
d-pad or arrows move, `A`/`Enter` opens or acts, `X`/`Y` do a row's other
actions, `B`/`Esc` back out one step (the engine passes them to the page on
this route, and the page closes itself from the bare toolbar), `LB`/`RB`
(`Q`/`E`) step between buttons or chat channels; the mouse hovers and clicks
the same buttons. Prompts follow the last device (Xelu pad or keyboard glyphs).
`?tab=` from walk-ups opens the matching pop-up (`cabinet&arg=cab_03`,
`inspect&arg=<relay id>`, `servers`, `clubs`, ...). It exposes every online
activity alongside walking up to physical stations in `hub_lounge`:

1. **Quick Play**: Queue matchmaking playlists (`duel`, etc.) over SpacetimeDB;
   completed sets report via `set_report` and update Fighter Cards (`card`).
2. **Duel Cabinets (`cab_01`..`cab_08`)**: Sitting at seats 0 and 1 launches a
   casual, **unrecorded** `setflow` duel over `bwlive-server --relay-only`
   (blind hero pick, FT2, infinite Rematch / Counterpick / Leave loop).
   Walking up to an occupied (`PLAYING`) cabinet calls `station_connect` and
   offers **Join Queue** or **Spectate** shortcuts directly into the host's
   existing Stiletto arena duel queue (`live:<host>`).
3. **Nearby Dedicated Servers**: Uses `cl_master` / DarkPlaces master
   (`PROTOCOLNAME "StilettoSwift"` + direct client ping) to populate 4 live
   Top Nearby Server kiosks in the Server Wing plus the latency-sorted
   **Nearby Servers** tab.
4. **Private Rooms**: Opens the existing pre-game lobby (`lobby-menu.xml` /
   `cl_lobby.c`) directly with room codes and custom-mode hosting.
5. **Proximity Clubs (v1 Social)**: Anchored to a latency `region_id` plus an
   optional local-scene label (e.g. `"SoCal"`, `"PNW"`, `"London"`), ranked by
   measured relay RTT and active nearby members. Includes `[TAG]` nameplates,
   roster, Club chat, and **Warp to Clubmate's Shard**.

## SpacetimeDB Transport (`src/net/stdb.c`)

- Cvars: `live_stdb_url` (e.g. `http://127.0.0.1:3000` or
  `https://maincloud.spacetimedb.com`), `live_stdb_db` (default `bwlive`).
- Identity & bearer token persist in `stdb_identity.txt`.
- Speaks SpacetimeDB's `v1.json.spacetimedb` WebSocket protocol (`ws://` via
  non-blocking POSIX sockets + RFC 6455; `wss://` via dynamically loaded
  `libcurl` `CURLWS_*`).
- Private network-address tables (`player`, `party`, `game_match`) remain
  private and are read only through scoped HTTP procedures (`state`,
  `station_connect`, `card`, `list_playlists`). Public Hub tables (`region`,
  `hub_room`, `hub_avatar`, `hub_spar_event`, `hub_station`, `hub_message`,
  `club`, `club_member`, `fighter_record`) hold zero IP addresses and stream
  live via SQL subscriptions.

## PurrNet accounts

Players may sign in to PurrNet and link the account to their lounge player;
PurrNet then holds the real copy of their fighter record. See
[purr-accounts.md](purr-accounts.md).
