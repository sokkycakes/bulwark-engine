# Sound and room effects

## Mixer

`src/sound/snd_main.c` is a software mixer. Channel 0 of an entity mixes any
number of samples, and an entity's other channels replace each other, as
fteextensions.qc documents for `sound()`. Distance and side panning are
worked out on the main thread, and SDL pulls mixed frames from its own
thread. Music (Ogg and MP3 decoded as it plays, WAV decoded when it
starts) is loaded and opened off the mixer lock, swapped in under it, and
mixed in last, so room effects
don't apply to it. Nor do they apply to sounds started with
SOUNDFLAG_NOREVERB (32; fteextensions.qc: "disables the use of
underwater/reverb effects on this sound effect"), or to menu and HUD sounds
(the engine's own local sounds and the `localsound` builtin): the mixer
runs the room over the world's sounds, then adds these dry.

Samples are decoded whole when they first load, except an Ogg longer than
about 12 seconds of stereo (2 MB of 16-bit frames; `SFX_STREAM_BYTES` in
`snd_mem.c`). Those keep the compressed file, and each channel playing one
decodes it as it mixes, through its own stb_vorbis decoder and a window of
4096 frames (`mix_stream` in `snd_main.c`). A game's own music played with
`sound()`/`soundupdate()`, such as Stiletto's match playlist, used to decode
a whole track (up to 170 MB) in the frame that started it. `soundlist` marks
streamed samples `S` and counts their compressed size. Low-memory builds
(`BW_LOWMEM`) still decode everything. `getchannellevel` reads 0 for a
streamed sample.

### Distance and direction

Sounds fall off the way Source's do. The attenuation a game passes picks a
sound level in dB, and the level drops with distance by the inverse
distance law. This section is written from Source's documented behaviour,
not its code:

- **Sound level.** Attenuation `a` names the level `L = 50 + 20 / a` dB.
  That is Source's soundlevel/attenuation pairing as the Valve Developer
  Community soundscript tables list it: 0.8 is SNDLVL_NORM (75 dB), 0.2 is
  140 dB. Quake's ATTN_NORM 1 comes out as 70 dB, ATTN_IDLE 2 as 60 dB and
  ATTN_STATIC 3 as about 57 dB. `a` is first scaled by
  `1000 / s_nominaldistance`, so that cvar (1000, FTE's name and default)
  stretches every sound's reach alike. Nuclide divides `s_nominaldistance`
  by a sound's radius to get its attenuation, so the cvar must exist under
  that name.
- **Falloff.** The gain is `min(1, 10^((L - snd_refdb) / 20) * snd_refdist / d)`
  at distance `d`. A sound is at full volume out to the distance where its
  level has fallen to `snd_refdb`, then loses 6 dB with each doubling of
  distance. `snd_refdb` 60 and `snd_refdist` 36 are the values Source
  games show in their console. They come from memory and haven't been
  checked against a Source game. A 75 dB sound is full out to about 200
  units, half at 400 and a fifth at 1000. A 140 dB gunshot is full almost
  anywhere. Below a gain of 0.002 (about -54 dB) a sound is silent.
- **Attenuation 0** plays everywhere at full volume (SNDLVL_NONE, "plays
  everywhere"). It is still panned by direction.
- **Direction.** For a sound fully to one side, the far ear keeps 30%.
  Inside `snd_refdist` the panning fades to centred, so a sound at the
  listener's own position isn't hard to one side. The listener's own
  sounds, and those flagged SOUNDFLAG_NOSPACIALISE, aren't panned.

Before 2026-10-27, attenuation 1 faded linearly to silence at 1000 units,
and attenuation 0 sounds weren't panned. The cvar was called
`snd_nominaldistance`, so Nuclide read 0 and every one of its sounds
played everywhere.

### In the background

While the window lacks focus or is minimised (alt-tab), the whole mix,
voice chat included, is scaled by `s_inactive`. FTE's name for it is
`s_inactive`, and `snd_inactive` is another name for the same cvar, as on
FTE: either name reads and sets one value, so the last one set wins, and
only `s_inactive` is saved to the config. 1, the default as on FTE (checked: fteqw64 reports
`s_inactive` "1"), keeps playing. 0 mutes, and a value between lowers the
sound to that scale. It takes effect at once, with no `snd_restart`.
`soundinfo` prints whether the window is in the background and the scale.
The frame rate is capped at `cl_idlefps` (60, FTE's default) at the same
time.

## Room effects (`src/sound/snd_dsp.c`)

### The game's reverb slots

These follow the interface fteextensions.qc describes (FTE_CSQC_REVERB):

- `setup_reverb(slot, reverbinfo_t *info, sizeof(reverbinfo_t))` fills a
  slot. The struct holds 26 floats and one int: density, diffusion, gain,
  gain HF, gain LF, decay time, decay HF and LF ratios, reflections gain and
  delay, reflections pan (vector), late gain and delay, late pan (vector),
  echo time and depth, modulation time and depth, air absorption, HF and LF
  reference, room rolloff, and the decay HF limit (int). These are the EFX
  reverb properties, in EFX units: linear gains, seconds and Hz.
- Slot 0 is no effect. Slot 1 is underwater; a game may reconfigure it.
- `SetListener(origin, forward, right, up, slot)` picks the slot. Nuclide
  fills slot 12 from its `env_soundscape` and `env_sound` entities (the
  latter through its `gs_*` EFX decls) and passes 12 here.

### Which effect plays

The checks run in this order; the first match wins:

1. `dsp_off 1` turns everything off.
2. The listener is in water, slime or lava (and `dsp_water` is non-zero),
   or the game picked slot 1. This plays slot 1 if the game set it,
   otherwise room type `dsp_water` (default 14). The direct sound is
   muffled as well.
3. `room_type 1..28` forces a GoldSrc room type. 0 means no effect, and the
   default of -1 leaves the choice to the game.
4. The game's slot, when the game has set one.
5. `dsp_automatic 1` (the default) guesses a room from traces. Every 0.5 s
   it casts nine rays (eight around the listener and one up) and measures
   the mean wall distance, the ceiling height, and how many rays reach sky
   or nothing. A Q3 face flagged SURF_SKY, or SURF_NODRAW on a plain
   solid brush (caulk), counts as sky, since nothing is drawn there; clip
   brushes (weapclip and the other *clip shaders, which carry the
   translucent content bit) are nodraw too but stay walls, as they smooth
   indoor rooms. duel_alley is boxed in by caulk under
   its `sky` key, and read as a closed 1.8 s room until 2026-11-25 (now
   about 1.1 s with weak reflections, as an alley open above). These set the decay time, density, reflection and late
   delays (at 13500 units/s), and in large open spaces a slap-back echo.
   The guess is only replaced when the room is clearly different (decay
   off by more than 25%, density by more than 0.25, or the echo appears or
   goes), because each change fades the tail.

Changing effects fades the wet signal out over 80 ms, clears the tail and
fades the new one in. `dsp_volume` scales the wet level. `dsp_show 1`
prints each change, and `dsp_info` prints the active effect.

### GoldSrc room types

There are 29 built-in presets matching GoldSrc's room type names: 0 normal
(none), 1 generic, then small, medium and large versions of metal (2-4),
tunnel (5-7), chamber (8-10), bright (11-13), water (14-16), concrete
(17-19), big (20-22), cavern (23-25) and weirdo (26-28). The values are
EFX parameters chosen here from each name's description, not measured from
GoldSrc.

### The effect

The effect is a fresh software design in the Schroeder/Moorer style:

- **Input:** the mono sum, low-passed so gain HF is reached at the HF
  reference, feeds a 0.45 s pre-delay line.
- **Early reflections:** six taps starting at the reflections delay and
  spread over 0 to 24 ms (scaled by density), alternated left and right,
  panned by the reflections pan's x.
- **Late reverb:** read at reflections delay plus late delay, with that read
  point moved by modulation depth × 2 ms at 1/modulation time Hz. It feeds
  eight parallel feedback combs per ear; the right ear's are 27 samples
  longer. Comb lengths are 1103 to 1601 samples at 44.1 kHz, scaled by
  0.35 + 0.65 × density. Each comb's feedback gives a 60 dB fall over the
  decay time. A one-pole low-pass in the loop makes the highs fall over
  decay × HF ratio instead; when decay HF limit is set, the ratio is
  capped at 1. Four series allpasses (gain 0.25 + 0.45 × diffusion) follow.
- **Tail level:** the tail is scaled by lategain × gain ÷ √(Σ 1/(1 − fb²)),
  so its energy doesn't grow with the decay time. With the generic preset,
  the tail's energy sits about 12 dB under an impulse's. The constant
  (LATE_LEVEL, 1.0) was set on 2026-11-25 from a capture: a 20 ms noise
  click played with `play` in duel_alley, `room_type 1` against `dsp_off 1`,
  gives a tail 12.3 dB under the dry click and an RT60 of about 1.4 s.
  Before that it was 0.12, chosen while the allpasses still had their extra
  gain; once they were fixed the tail sat near -30 dB and could barely be
  heard. A busy mix (`play` of a gunshot every frame) in `room_type 10`
  clips 10% of samples against 8.5% dry.
- **Echo:** a feedback delay at the echo time (0.075 to 0.25 s), with
  feedback 0.55 × depth, feeding the tail and heard directly.
- **Not modelled:** gain LF and decay LF ratio, late pan, air absorption
  and room rolloff are read but have no effect.

Checked offline by feeding an impulse through `S_ApplyDSP`: each preset's
measured RT60 comes out within about 0.3 s of its decay time, the
difference being pre-delay and measuring windows, and the generic tail sits
at -12 dB. (That level was measured before the allpass fix; see Tail level
for the 2026-11-25 recalibration.)

## Player movement

`PM_Move` lifts a box that starts inside the world (for example a spawn
point set into the floor) up to 18 units, or moves it up to 4 units
sideways, before moving it. Without this, a trace that starts partly in
solid could pass through the floor.
