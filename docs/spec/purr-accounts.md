# PurrNet accounts for the Online Hub

Players can sign in to a PurrNet account (PurrNet's hosted backend, or a
self-hosted [PurrBackend](https://github.com/PurrNet/PurrBackend), MIT) and
tie it to their lounge player. SpacetimeDB keeps running the lounge itself
(movement, chat, cabinets, sparring, clubs); PurrNet is the home of the
player's account and the real copy of their profile data. Players who never
sign in use the lounge exactly as before.

## Who holds what

| Data | Real copy | Working copy |
| --- | --- | --- |
| PurrNet account (player id, sign-in methods) | PurrNet | none |
| Lounge identity (`stdb_identity.txt`) | SpacetimeDB | none |
| Which PurrNet account a lounge identity is | SpacetimeDB private table `purr_account` | none |
| Fighter record (sets, wins, losses, heroes, days) | PurrNet player data `server.stiletto_record` | `fighter_record` table |
| "This player is signed in" badge | SpacetimeDB public table `purr_profile` | none |

PurrNet's default policy lets a player's own client read `server.*` keys but
never write them, so only this module (with the secret key) changes a
fighter record on PurrNet. Records of players who are not linked stay only in
SpacetimeDB, as before.

## Flow

1. **Sign in (game → PurrNet).** `purr_signin [name]` sends
   `POST {purr_auth_url}/api/lobby/auth` with `Authorization: Bearer
   <purr_project_key>` and `{provider: "system-uuid", credentials: {deviceId,
   displayName}}`, the same request PurrNet's Unity SDK sends. The device id
   is random, made once, kept in `purr_device.txt`; the session (7 days) in
   `purr_session.txt`. On start a saved session is checked with
   `GET /api/lobby/auth`; an ended one signs in again.
2. **Ticket (game → PurrNet).** Once the lounge connection is registered
   (and `purr_autolink 1`), the game asks `POST {purr_backend_url}/api/player/ticket`
   for a one-time ticket (2 minutes, one use, proves only this player).
3. **Link (game → SpacetimeDB → PurrNet).** The game calls the procedure
   `purr_link(player_id, ticket)`. The module redeems the ticket with
   `POST {backend}/api/server/tickets/verify` and the secret key. Only a
   `{valid: true, playerId}` answer for the same id links. The same PurrNet
   account signing in on another PC moves its link there.
4. **Record.** On link, PurrNet's `server.stiletto_record` (if any) replaces
   the lounge's copy; if PurrNet has none, the lounge's copy is written there.
   Every recorded set (`set_report`) queues the linked players in
   `purr_outbox`; the scheduled procedure `purr_flush` writes them to PurrNet
   (20 per run, failed writes retried after 30 s).

The session token never goes to SpacetimeDB; the lounge only ever sees the
ticket. `card` answers carry `"purr": true` for linked players.

## Keys

| Key | Where | Never in |
| --- | --- | --- |
| Public `pk_pub_...` | cvar `purr_project_key` (shared with the PurrNet relay, `src/net/purr.c`) | nowhere secret; it ships in the game |
| Secret `sk_...` | private row of `purr_config` in the SpacetimeDB database, set by an operator | the repo, the game, configs, public tables, logs, chat |

The game refuses an `sk_` or `ak_` key in `purr_project_key`.

## Setting it up (operator)

1. Publish the module as usual (`services/live/stdb/publish.sh bulwark-live`).
2. Copy the **secret** key (`sk_...`) from the PurrNet dashboard's API keys page.
3. As the database owner (the `spacetime login` that published it), run
   `services/live/stdb/purr-configure.ps1` (Windows) or `purr-configure.sh`.
   It asks for the key without showing it and never writes it anywhere, then
   runs `purr_check`, which should answer `"key_ok":true`. (`purr_check`
   redeems a made-up ticket; a working key gets PurrNet's `ticket_rejected`.)
4. The game's default `purr_project_key` is the Stiletto project's **public** key (`PURR_DEFAULT_PROJECT_KEY` in `src/net/purr_auth.h`).

Running the script again with an empty key clears the settings and turns
linking off. The key sits in the private `purr_config` table, which only the
database owner can read with SQL.

## Console

| | |
| --- | --- |
| `purr_signin [name]` | sign in with this PC (name defaults to `name`) |
| `purr_link` | link now (normally automatic on connect) |
| `purr_signout` | forget the session here and unlink this lounge player |
| `purr_status` | state, player id, link |
| `purr_state` | read-only JSON for menus: `{status, signed_in, linked, name, error}` |
| `purr_auth_url`, `purr_backend_url`, `purr_scope`, `purr_autolink` | defaults `https://purrnet.dev`, `https://backend.purrnet.dev`, `production`, `1` |

## Limits to know

- PurrNet allows a game server 1,200 requests a minute per project and
  scope: one sign-in link costs two or three, one recorded set one per linked
  player. Nothing per-frame goes to PurrNet.
- The display name on the lounge is still the game's `name`; PurrNet proves
  *which account*, not the name. (PurrNet's server API has no route that
  reads a player's display name.)
- Inventory, friends, stats and rewards are not built. They go the same way:
  the module writes them with the secret key, players only read.

## Testing locally

`tests/live/purr_link.sh` runs PurrBackend (local identity, keys
`pk_pub_local` / `sk_local`) and a SpacetimeDB standalone built with
`--features allow_loopback_http_for_tests` (SpacetimeDB refuses loopback
and private addresses otherwise), then signs in, links, reports a set and
checks PurrNet's copy.
