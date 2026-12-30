# The lobby page

The game's pre-game lobby on Panorama: the console-style party lobby of
[ui-lobby-template.md](ui-lobby-template.md), showing and changing the real
lobby ([lobby.md](lobby.md)). It has no placeholder data.

Everything that opens the lobby gets it (`menu_webcore_lobby`, hosting or
joining from the title menu or the hub, a finished duel set):
`cl_webcore.c` opens `layout/lobby/live.xml` where a menu asks for
`layout/web/lobby-menu.xml`.

## Looks

`lobby_style` (archived) picks the look the next time the page opens:

| Value | |
|---|---|
| `combined` (default) | the Reach layout, with a big plate for the local player over the player list |
| `reach` | the Reach layout, the player list alone |
| `odst` | the ODST layout with tall nameplates; a lobby of more than four seats uses the player list |
| `mythic` | the Halo 3 layout with player cards |
| `classic` | the page before this one, `layout/web/lobby-menu.xml` |

The player list follows sokky's Figma file (playerListHeader,
playerNameplateBig, playerListSmall, playerListbigTeam): players over seats, a
light plate for the local player, a plate in the seat's colour for each of the
others, with the seat number behind the name. Past eight players it becomes two
columns of small plates under a plain plate for the local player, with room for 29 in all (a lobby
holds 16 today); left and
right move between the columns. Ready is a check in the picture's place, and
a crown on the tab left of a plate marks the party leader. In the
two columns the leader comes first and the crown is inside the plate (on the
tab when the leader is you). The art
is `images/lobby/`.

An unknown value draws `combined`. A look is an entry in `LOOKS` in
`lobby-live.js` (class names and roster kind) plus its stylesheet, so all of
them share the same rows, flyouts and input.

## What it does

| Row | Flyout |
|---|---|
| RULES | the rulesets that can run |
| MAP | the maps the ruleset allows, with their picture |
| LIMITS | time and frag limits; "Other..." takes a typed number |
| BOTS | set by rules, fill, none or a number |
| SERVER | this PC or a dedicated server, seats, public, name, password |
| START GAME | starts at once, or stops the countdown |

A guest sees the same rows with the host's values and can't open them.
Flyouts are rebuilt from the lobby's state, so a change made elsewhere (the
console, a map the new ruleset doesn't allow) shows while one is open. The
page keeps no copy of a setting: it sends the command and shows what the
lobby then says, and a refusal goes on the status line.

| | Keyboard | Pad |
|---|---|---|
| Move / choose | arrows, Enter | d-pad, A |
| Ready, or cancel the countdown (host) | X | X |
| Chat | Y | Y |
| Game menu | Tab | Start |
| Back / leave (asks first) | Esc | B |

Right from the rows goes to the player list. With the mouse, everything
above can be clicked, including the key legend; clicking outside a flyout
closes it, and clicking the room code copies it. While a question or a line
being typed is open, clicks don't reach what is under it. On a pad, text is
typed with an on-screen keyboard (X deletes, Y is a space, LB shifts, Start
is done). The legend follows the device in use.

A lobby with a password asks the guest for it here.

## Files

- `scripts/lobby/lobby-model.js` (`LobbyModel`): asks for the lobby and the
  chat five times a second and tidies the answer; each action returns "" or
  the reason it was refused.
- `scripts/lobby/lobby-live.js` (`LobbyLive`): the screen.
- `styles/lobby/lobby-live.css`, with the template's styles under it.
- `layout/lobby/live.xml`.

Titles are Akzidenz-Grotesk Extended (`Akzidenz-Grotesk BE Ex`), row labels Setback
at 17.78 px (two screen pixels to each of its own at 1080p) and the rest
Liberation Sans, which has Arial's metrics. The game carries the first two and
`webcore_fonts.cfg` registers them; without them the page uses Trade Gothic
or Liberation Sans, and hooge 05_57.
The icons are `images/hub-icons` (Lucide, ISC). No Halo art or fonts are used or included. A map without a
picture shows NO PREVIEW.

## Testing

`LobbyLive.key('down')` drives it and `LobbyLive.state()` says what is
focused and open:

```
bulwark -basedir B -game base -width 1280 -height 720 +exec t.cfg
  in 2 lobby_create_offline
  in 2.3 menu_webcore_lobby
  in 4 "ui_key ENTER"
  in 5 "ui_eval 2 $.Msg(JSON.stringify(LobbyLive.state()))"
```

`ui_click <x> <y>` clicks. Two clients on one PC work with
`lobby_create_lan` and `lobby_join 127.0.0.1`.
