# The online match flow (Stiletto Swift sets)

How a player finds an opponent, plays a set and moves on, the way fighting
games do it (SF6, Tekken 8, Guilty Gear Strive): search from a hub, an
opponent card, a blind hero pick, a set of games with a counterpick for the
loser, then rematch or leave. The rules live in the game (Stiletto's arena
director, `base/src/rules/arena.qc` in the nuclide repo); the screens and
the glue to Bulwark Live live in the engine.

## The flow

1. **Title**: Find Match opens the online hub (`menu_webcore online`).
2. **Online hub** (`layout/web/online.xml`): connects to Bulwark Live,
   shows your fighter card, and offers Casual Duel (first to 2), 2v2 (not
   ready: Stiletto has no 2v2 rules yet), Private Room (an online lobby with
   a room code), Training, the after-a-set choice and Back.
3. **Searching**: the ribbon shows the time; Esc cancels. Training (T) loads
   a local map (`setflow_training_map`, duel_alley) and keeps searching, with
   the ribbon over the game.
4. **Opponent found**: both fighter cards, VS, for `live_match_delay` (3) s.
   No decline. Then the host loads the map and the other player connects.
5. **Hero select** (SELECT), laid out loosely after Deadlock's pre-alpha
   hero select (`layout/web/setflow-v2.xml`; `setflow_layout` switches back
   to the grid in `setflow.xml`): the hero's name, line, blurb and kit on
   the left, the hero large in the middle, how the pick works and the
   opponent's status on the right, the roster strip with Lock In along the
   bottom. The middle is the hero's model, posed in its
   idle and drawn live into a render target (`$rt:heropreview`), and the
   roster tiles and the reveal show portraits shot from each model
   (`$rt:portrait_<hero>`); see Hero pictures below.
   It is a blind pick with a 20 s timer. Neither side sees
   the other's hero until both lock in (or the timer locks them: anyone
   without a hero gets a random one). Then the reveal, 2.5 s.
6. **Games**: each game is best of 3 rounds, a game ends early on a majority.
   The set is first to 2 games. The set strip at the top shows both names,
   games won and the game number.
7. **Between games**: the game's result, then a 10 s select where only the
   loser may change hero (the counterpick). The winner's hero stays locked.
8. **Set end** (SET END): the result, each game's rounds, and a menu of five
   choices, 15 s (see "After a set"). The opponent's pick shows as a red tag
   with their name on that row.
9. **Leaving**: both players see why ("Rematch declined", "No rematch: time
   ran out", ...) and leave the server 2.5 s later, each to where their
   choice says. Live doesn't pair two players who just played again for 10
   minutes, unless one of them has searched for a minute (the duel
   playlist's last stage) and nobody else turned up.
10. **Someone leaves a running set** (pause menu: Forfeit Set, or the game
    closing): the other side wins by forfeit. The set end screen says who
    left and whether they were behind. The leaver gets a quit on their card,
    or a disconnect if they timed out. Leaving a set yourself goes back to
    the hub without searching again. The host leaving can't be recorded
    (see live.md, Fighter records).

Every finished set is reported to Live by the host and shows on both fighter
cards: sets, wins and losses, finished-set percentage, quits (and quits
while behind), disconnects, runbacks, forfeit wins, the last 10 results, the
heroes played most, and active days (the matchmaking seniority).

## After a set

The set end menu (sokky 2027-01-02), one column:

| Choice | Game vote | What it does |
| --- | --- | --- |
| Rematch | 1 `set_rematch` | a new set at once, same heroes |
| Choose Character | 2 `set_rematch_hero` | a new set; this player picks again (through the hero select) |
| Go to Private Lobby | 4 `set_lobby` | on together in a private lobby |
| Return to Matchmaking | 3 `set_leave` | leave, search the same playlist again (Hub or online page). Shown only after a matchmade set |
| Return to Main Menu | 3 `set_leave` | leave for the title; forgets the Hub and any lobby |

When the players pick different things:

- Everyone picks one of the first three: if anyone picked the lobby, all go
  to the lobby (the set closes with `arena_set_closed` "lobby"); otherwise a
  runback in which only the Choose Character players pick again.
- Anyone leaves (or quits, or the timer runs out): the set closes. A leaver
  goes where they chose; anyone who picked a rematch or nothing goes back to
  where the set started (the lobby that started it, the Hub, or the online
  page; `set_after search` searches again from there).
- A lobby pick whose opponent left still goes to a lobby, alone.
- Bots always pick Rematch. Private Lobby against bots opens an offline
  lobby with one bot on the set's map and rules.
- After a forfeit only the last three can be picked.

The private lobby: a set a lobby started goes back to that lobby (its own
leader opens it again, as before). Otherwise whoever picked it first leads
it (sokky's choice, after Street Fighter 6's post-match custom room): the
game publishes that slot as `arena_lobbylead`; the leader's client opens an
"online" lobby with the set's map and rules the moment the set closes, still
connected, and sends its room code with `set_lobbycode <code>` (the Live
party's code, or one of its own that LAN discovery finds); the game
publishes it as `arena_lobbycode` and the others join by it (they wait up to
2.5 s more for it). Without a code they try the leader's address (the host
knows its clients' addresses; a guest tries the set server's). Over a Live
relay with no code there's nothing to follow: a notice, then the set's start.

## The game's side (Stiletto)

`arena_setFirstTo` (0) turns set play on; a Live duel's mode sets it to 2
before the map loads. The arena director publishes everything in
serverinfo (keys documented in `rules/arena.h`): `arena_state`, `arena_set`
("firstTo game wins1 wins2 runbacks result winnerSide counterSide"),
`arena_lock`, `arena_vote`, `arena_ents`, `arena_heroN`, `arena_deadline`,
`arena_set_log`, `arena_set_left`, `arena_set_closed` and `arena_set_serial`
(goes up when a set closes, which tells clients to leave). Client commands:
`selecthero <id>`, `lockhero`, `set_rematch`, `set_rematch_hero`,
`set_lobby`, `set_leave`, `set_lobbycode <code>` (the lobby leader only). A finished set is reported with `live_set_seat` and
`live_set_report` console commands, which an engine without Live ignores, so
the same progs run on FTEQW (sets work there; nothing is recorded).

## The engine's side

`src/client/cl_setflow.c`:

- opens `layout/web/setflow.xml` over a set game (and over a training map
  while searching), and gives it input only while the player has something
  to choose (an unlocked hero, an unvoted set end);
- the page bridge: `getflow` (JSON: the arena keys, your slot from
  `arena_ents` and your entity number, your hero, Live's state, the notice,
  `set_after`, seconds since the last match formed) and `flow:<verb>`:
  `connect`, `game:<id>` (sets `live_game` if empty), `queue[:playlist]`
  (both refused with no `live_server`; `queue` then posts the notice
  "Online services are not connected in this build..."),
  `cancel`, `training`, `pick:<hero>`, `lock:<hero>`, `rematch`,
  `rematch_hero`, `leave`, `choose:<1..5>` (the set end menu, once),
  `after:search|menu`, `hub`, `card:<id>`, `dismiss`;
- leaves the server when `arena_set_serial` goes up, then goes where the
  set end choice says ("After a set"); after an unexpected end (the host
  left, the connection dropped) it opens the hub with a notice;
- resets `arena_setFirstTo` to 0 after a set, so local games aren't sets.

The pause menu turns its host menu, team and vote items off in a set and
calls Leave "Forfeit Set" while the set runs.

`src/server/sv_livesets.c` turns the game's `live_set_seat` /
`live_set_report` into a Live `set_report` (edicts to Live ids; a player who
dropped is reported from a short list of recent drops, with "timed out" as a
disconnect).

`setflow_ui.py` in `tests/live` runs two windowed clients on their own Xvfb
displays through all of this with key presses only (xdotool), and takes a
screenshot of each screen.

## Hero pictures

Stiletto has no portrait art: the select makes its pictures from the
heroes' models, the way FTE menus show a player model through a render
target. The engine draws a model on its own (`R_ModelShot`,
`src/render/r_modelshot.c`) into a named image, which the UI shows with
`src="$rt:<name>"`:

- `flow:preview:<hero>` sets the hero on the stage; while the select is
  up, `$rt:heropreview` (512 x 608) is drawn again every frame, the model
  playing its idle, turned 20 degrees. The reply says whether the hero has
  a model (`{"ok":true,"model":true}`); without one the stage shows the
  hero's initial.
- `flow:portraits:<hero>,<hero>,...` makes `$rt:portrait_<hero>`
  (264 x 224, head and shoulders) for each and draws them over the next
  frames, once. The reply lists those that have a model
  (`{"ok":true,"have":[...]}`).

The model and its idle come from the hero's entityDef
(`decls/def/heroes/<hero>.def`, `model` and `act_idle`, following
`inherit`). A `$MACRO` frame or a name the model lacks falls back to the
model's idle1, idle, stand1 or stand, then frame 0. Framing is measured,
not configured: the model is drawn small, the box its pixels cover is
found, and the camera moves onto it (a portrait frames the top of that
box, centred on the head). The light is a fixed studio light, not the
map's, on a transparent background. `modelshot <model> <file.png> [w] [h]
[portrait] [anim] [yaw]` writes the same shot to a file.
