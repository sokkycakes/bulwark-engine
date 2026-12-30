# Lobby template (console-style party lobbies)

A base UI template for party lobbies in the style of the Halo 3, Halo 3:
ODST and Halo: Reach lobbies, built from the JTF lobby mockups. It is
Panorama layouts, styles and scripts with placeholder data and no game art,
meant to be copied or included by a game and filled with its own content.

| Open with | Layout | What it is |
| --- | --- | --- |
| `exec panorama/lobby-odst.cfg` | `layout/lobby/odst.xml` | ODST campaign / Firefight lobby with leaf flyouts and the tall roster nameplates |
| `exec panorama/lobby-reach.cfg` | `layout/lobby/reach.xml` | Reach campaign / Firefight lobby with the sliding roster and select screens |
| `exec panorama/lobby-combined.cfg` | `layout/lobby/combined.xml` | the Reach lobby with ODST's nameplate for the local player only |
| `exec panorama/lobby-mythic.cfg` | `layout/lobby/mythic.xml` | Halo 3 custom games lobby with selection screens and team change |

Each opens with input, so it works with no map running; `ui_close all`
closes it.

The game's own lobby is built on this template: see
[ui-lobby.md](ui-lobby.md).

## Files

- `scripts/lobby/lobby-kit.js`: the shared pieces (below). No game data.
- `scripts/lobby/lobby-{odst,reach,mythic}.js`: one script per style. Each
  starts with a `DATA` object of placeholder content (mission, arena, skull,
  game type and map names, players, help lines).
- `scripts/lobby/combined.js`: sets `LobbyOptions.nameplate = "odst"`.
- `styles/lobby/lobby-kit.css`: colour tokens (the mockup palette), font
  roles, legends, the message band and the shared slide and fade moves.
- `styles/lobby/{odst,reach,mythic}.css`: positions and states per style.
- `lobby-fonts.cfg`: registers the fonts (see Fonts).

Coordinates are the mockups': a 1280 x 720 stage (Reach's space) with the
Halo 3 / ODST 1152 x 640 canvas at (64, 40) inside it. The layouts set
`bwdesignheight="720"`, and the stage shrinks to fit views narrower than
16:9 (`LobbyKit.stage`).

## Using it in a game

Give the skin your content before its script runs. Add a script to the
layout ahead of the skin's script that sets `LobbyData.odst`,
`LobbyData.reach` or `LobbyData.mythic` to an object shaped like that
skin's `DATA`. Or copy the skin and edit `DATA`.

Every choice is sent to the client game as
`CSQC_UIAction(view, "lobby", json)` (`Menu_UIAction` when the menu progs
opened the view). The JSON is `{"what": ..., ...}`:

- `start`, `countdown`, `countdown_cancel` and `countdown_delay`
- `switch_lobby`, `leave` and `back`
- `join {slot}` (a guest signs in on an empty slot) and `player {slot, name}`
- `team {slot, team}`
- `flyout {id}`, `picker {id}` and `selection {id}`, sent when a picker opens
- `skull`, `mission`, `arena`, `difficulty`, `scoring`, `network`, `max_party`, `game` and `map`, each sent with the picked value

To route them elsewhere, replace `LobbyKit.hooks.send( what, data )`. Each
skin also returns an object with `key(action)`, `state()`, `setLeader(bool)`
and `addPlayer(name)` (ODST adds `setTalking(slot, bool)`). A game feeds the
real party in through these, and tests drive the skin with
`ui_eval <view> "OdstLobby.key('down')"`.

## Kit (`LobbyKit`)

- `make(type, parent, class, {x, y, w, h, style, text, src, hit})` creates
  a panel positioned in stage pixels. `label(...)` makes a text label.
  `glyph(parent, "A")` draws a pad button from `images/glyphs/xbox360`.
  `hints(parent, [["A","Select"], ...])` builds a button legend; a third
  member names the action a click on it does. A page can set `skin.glyph`
  to pick the picture (`{src}`) or a key cap (`{cap}`) for a button.
- `input` is a layer stack. Keys arrive as Bulwark `key` events and are
  mapped to actions: `up` `down` `left` `right` `accept` `back` `x` `y`
  `start` `lb` `rb`. The top layer gets the action. A `modal` layer (a
  flyout, picker or dialog) keeps it from the layers below it. `lock(ms)`
  holds input while a transition plays. `input.filter.on`, when set, sees
  every key first (typing).
  - Pad: d-pad, A, B, X, Y, Start/Menu, LB and RB.
  - Keyboard: arrows or WASD, Enter or Space, Escape or Backspace, X, Y (or
    F), Tab for Start, and Q/E or Page Up/Down for LB/RB.
  - Mouse: hovering moves focus once the pointer has really moved, and a
    click on the focused row confirms it.
- `List({rows, focus, wraps, onFocus, onConfirm, disabled, skip})` is a
  focus list. A confirm on a disabled row shakes it.
- `Countdown(seconds, onTick, onDone)` has `start`, `cancel` and
  `delay(s)`.
- `odstCard(parent, player, x, y, join)` draws the ODST nameplate, styled
  by `odst.css`.
- `band(stage, title, body, keys)` shows a full-width message band. A or B
  closes it.

## Behaviour

The behaviour is meant to match the source lobbies. Each item below says
where it comes from:
- **tags**: read from the extracted UI tags (the private reference in the
  project files, `halo-ui-ref/`).
- **mockup**: drawn in the mockups.
- **template**: a choice made for this template.

### ODST (`lobby-odst.js`)

- **List.**
  - Seven campaign rows at offsets 0, 25, 53, 78, 103, 127 and 157 from y 85, with START alone between the lines at 238 and 270 (tags).
  - Firefight has six rows and no Scoring (tags).
  - The list wraps (template).
  - The START text switches between START / RESUME SOLO / CO-OP GAME as the party and the Mission choice change, and Firefight shows START FIREFIGHT (tags: the strings; the switching rule is the template's).
- **Co-op note.** The overwrite warning shows in the status area when a co-op campaign party has START focused (mockup).
- **Flyouts.**
  - A opens the row's flyout. Its grey title tab (x 73-304) lands on the row that opened it, followed by the grey block (304-580) and the dark column (580-856) (tags: the bounds shift per row).
  - Switch Lobby, Network and Scoring start their list in the tab row (tags for Switch Lobby and Scoring).
  - Up and down move inside the flyout, A picks and writes the choice back into the row, and B closes it unchanged.
  - The lobby row under the flyout loses its focus bar while the flyout is open.
  - The flyout fades and slides 24 px over 150 ms. The ODST timing could not be read from the tags, so this is the template's.
- **Mission flyout.**
  - Resume Solo, Resume Co-op and Replay Mission (tags).
  - The resume rows show a saved-game summary (mockup).
  - Replay shows the mission column: right or A moves into it, locked missions shake, and left or B moves back out (tags: column and badges; mockup: the moves).
- **Skulls flyout.**
  - 8 primary skulls in a 4 x 2 grid and 4 secondary below, in 75 x 70 cells (tags).
  - The d-pad moves in the grid and A toggles the focused skull, with its details on the right (mockup).
  - Firefight offers only the secondaries (tags: its summary counts only secondaries).
- **Difficulty flyout.** Four rows 26 px apart, a description under the line and a large icon on the right (tags, mockup).
- **Roster.**
  - Right moves focus to the four 286 x 124 cards 132 px apart, and left or B returns to the list (tags: card layout; template: the moves).
  - A focused card fills white on its right part and its edge lines brighten (tags/mockup).
  - The talk ring shows for talking players.
  - A on an empty "(A) Join" card adds a split-screen guest (template).
- **Start.**
  - START runs a 5 second countdown in the status area.
  - The leader's X (or B) cancels it, and a party member's X delays it by 3 seconds (tags: the "cancel" and "delay" strings; template: the delay length).
  - When it ends, the game gets `start` and the template shows a STARTING GAME band.
- **Settings (Start).**
  - A Settings flyout offers Maximum Party Size and Leave Lobby (template).
  - Maximum Party Size opens the full-width band dialog with a 5-step slider (1-4, Closed). Taken slots are dark and the slider can't go below the current party (tags/mockup).
- **Moves.**
  - On entry the left column slides in from x-540, holding 333 ms and then moving for 333 ms, and the roster fades in over 250 ms (Halo 3 lobby tags; ODST's were unreadable).
  - Switching lobby plays the slide out and back in.
- **Party leader.** A party member's settings rows are disabled (they shake), and the leader line shows (tags: string; template: the rule).

### Reach (`lobby-reach.js`)

- **List.** Five rows 28 px apart at (214, 423). The list wraps and starts on START GAME (tags: `wrap 1`, `initial_selected_item_index 4`).
- **Help.** Each row's help line shows under the list (tags: the table; the text here is the template's own).
- **Roster focus.**
  - Right hands focus to the roster (tags: `right_focus_to roster_list`).
  - The data block slides to x-610 and fades over 600 ms. The roster slides from x 735 to 301 and the player details fade in.
  - Left or B reverses it, with the block coming back over 400 ms (tags: `datablock_slide_out` / `_in` keyframes).
  - Reach also tilts the screen 15° (`screen_tilt_left/right`); the template doesn't, because Panorama has no perspective.
- **Select screens.**
  - A on a row slides the data block out and that row's select screen in at the same place.
  - A picks and B slides back.
  - In the Skulls screen, A toggles the focused skull.
  - Y opens Select Network, and Start opens a Lobby menu (Campaign, Firefight, Leave).
  - Reach's own select screens are separate full screens with their own art. These keep only their motion and list (template).
- **Countdown.** Reach's countdown number shows at the right of the status line, and the leader's X cancels it (tags: positions and strings).
- **Combined.** The local player's row is the ODST nameplate, and the slim rows and party bracket follow it (mockup).

### Halo 3 (`lobby-mythic.js`)

- **List.** Five rows at offsets 0, 26, 52, 78 and 109 from y 85, with an extra 5 px before START GAME (tags).
- **Selection screens.**
  - A on a row slides the lobby channel out to x-540 and a selection channel in, each on the 666 ms beat.
  - A picks and B returns (tags: channel motion; template: the selection screen's look).
- **Roster.**
  - 16 rows 32 px apart from y 64, a party bar and "Looking for player..." (tags).
  - A focused row grows to 44 px, its emblem and rank grow, and the service tag shows (tags: the widgets; mockup: the sizes).
- **Team change.**
  - LB or RB on your own row previews the next team, and the team bar pulses. The legend swaps to Confirm / Cancel.
  - A applies the change after `team_change_delay` (1000 ms), and B cancels (tags: constants and legend).
- **Prior Game Stats.** X opens Prior Game Stats when no countdown is running (tags: legend).

## Fonts

There are three roles. The styles list the face the mockups were made with
first and a shipped stand-in after it.

| Role | Used for | Face | Stand-in |
| --- | --- | --- | --- |
| `--lk-head` | screen titles | Akzidenz-Grotesk BE Extended (commercial) | Liberation Sans Bold |
| `--lk-sub` | row labels (`SKULLS:`, `MISSION`) and flyout tabs | hooge 05_57 at 16 px (twice its native 8 px) | - (it ships) |
| `--lk-body` | everything else | Arial (Microsoft) | Liberation Sans, same metrics |

`lobby-fonts.cfg` registers Liberation Sans and hooge from the engine. It
also tries `panorama/fonts-lobby/lobby-private/` for
`akzidenz-grotesk-be-ex.otf`, `arial.ttf` and `arialbd.ttf`, which are
gitignored (`**/lobby-private/`) and only warn when missing.

Text is drawn through gdifont the way GDI draws it (`ui_gdifont 1`). The
Akzidenz .otf is CFF, so it stays on Panorama's FreeType path and titles
come out smooth, as in the mockups.

## Not done

- Reach's screen tilt.
- ODST's own flyout timings (its animation tags had no readable labels).
- Stick navigation and key repeat timing (Halo: 325 ms, then every 100 ms).
- Theater, Forge and Matchmaking lobbies.
- Real art: every picture is a labelled placeholder (`.lk-ph`) for a game
  to give a `background-image`.

## Testing

Under Xvfb with a GL build, each scripted state was rendered and
compared with the mockups:

```
bulwark -basedir B -game base -width 1280 -height 720 +exec panorama/lobby-odst.cfg
  +in 2.3 "ui_eval 1 OdstLobby.key('up')" ... +in 6 "screenshot name" +in 6.5 quit
```

`ui_eval 1 console.log(JSON.stringify(OdstLobby.state()))` prints the
focus, open flyout, layer count and countdown state to the log.
