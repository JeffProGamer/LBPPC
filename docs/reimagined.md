# LBP3 Reimagined (v1.30)

A layer of PC-only additions on top of LBPPC. The game still runs LittleBigPlanet 3 **1.28** from your own dump: the
"v1.30" is what the badge shows, not a different game build. The network/protocol version stays 1.28, so Refresh and
shadNet servers see the same game as any LBPPC player. Your game and update folders are only read, never written.

LBPPC's code, credits and licences (GPL-2.0-or-later, GPL-3.0 for the launcher) are unchanged; everything below is
under the same licences.

## The version badge

`gpu/shim/lbp3_reimagined.cpp`, drawn by the in-game overlay (Dear ImGui) at the top left.

- It waits until you are in the game: the Pod, a level, Create (the place the runtime reads for Discord,
  `runtime_lbp3_place`). Never over the boot logos, the intro film or a loading screen, and it hides again while a
  level loads or a film plays.
- A stitched cardboard cut-out: chunky ink outline, hard drop shadow, cardboard fibres, dashed stitches, a round
  Popit pod medallion with Sackboy (`Popit.TTF`, glyph `A` / 0x41).
- The intro (about 3.5 s): the card drops in from above and swings like a hanging tag, lands with a squash and a
  puff of cardboard dust; the medallion pops in spinning; an ink scribble crosses out `v1.28`, which squashes away;
  `v1.30` springs in with sparkles and score bubbles; a red stitched sticker is slapped on and **REIMAGINED** is
  stamped onto it one letter at a time. A shine runs over the card now and then, and it breathes gently.
- Every move is a damped spring (`x'' = -k(x - target) - c x'`, stepped at a fixed 240 Hz so it moves the same at
  any frame rate).
- Afterwards the card, the medallion and the sticker fade away and the words slide into the corner: just
  **v1.30 REIMAGINED**, see-through (55 %), so the game shows through it (**Keep badge on screen**, on by default);
  turned off, the whole badge pops away after about 7.5 seconds.
- **Insert > Game > LBP3 Reimagined**: Version badge (on/off), Keep badge on screen, Replay badge.
- The launcher shows the same badge over its banner with the same timeline and springs (its resting words at 70 %, the
  banner being darker), has the switch on **Extras > Menus and trophies** and a **Replay badge** button
  (`launcher/reimagined_badge.py`, rendered with PIL from the same fonts).

## The animated Insert menu

`gpu/shim/bbport_overlay.cpp` (`AnimateMenu`). When the Insert menu opens, the whole sheet pops open from its centre
(a back-out ease: a little small, past full size, settled in about 0.4 s). Each time a page shows, its rows cascade
in from top to bottom, each sliding in from the right with a small overshoot. Only the drawn picture moves (the draw
lists, after ImGui has laid the menu out): every switch, stepper and button keeps its real place, so the mouse and the
controller work as before, also mid-animation.

LBP3's own menus (the Pod, the Popit, the pause menu) are drawn by the game and are not changed.

### Fonts

From `E:\LBP3 REIMAGINED\Fonts\LittleBigPlanet\` (inspected: `cmap` and `name` tables, previews in
`E:\LBP3 REIMAGINED\_font_preview\`):

| File | Family | Used for |
|---|---|---|
| `Core Bandi Face.TTF` | CoreBandiFace Regular | the lettering (readable LBP UI face, Latin-1 and more) |
| `Popit.TTF` | Popit Regular | icons: 0x21-0x7E pictures (pod, Sackboy poses, buttons), 0xE000 |
| `Aracne Condensed Regular.ttf`, `Crikey Squats Regular.ttf`, `Eigerdals Heavy.OTF` | | not used |

They are looked for in `LBPPC_REIMAGINED_FONTS`, `fonts\` next to the game, then the workspace's
`Fonts\LittleBigPlanet` (run.py sets `LBPPC_REIMAGINED_FONTS` when it finds them). The font files are not part of the
repository; without them the badge uses Fredoka and a drawn pod.

`lbppc.ini`: `reimagined_badge=1`, `reimagined_badge_stay=1`.

## Sun raycast

`gpu/shadps4/video_core/host_shaders/post_process.frag`, settings from `lbp3_reimagined.h` (push constants in
`host_passes/pp_pass.h`, filled in `vk_presenter.cpp`).

A screen-space pass in the final post-process step (the one that already applies gamma), so it costs no extra render
pass or image:

- **Light shafts:** from each pixel, a ray-march toward the sun; bright, open samples along it light the pixel, fading
  with distance. Interleaved-gradient-noise jitter hides banding at low step counts.
- **Haze:** a warm glow growing toward the sun, scaled by Scatter / fog.
- **Soft contact shadows:** a short march toward the sun; a sample much darker than the pixel is taken as a shape in
  the light's way. Softness widens the march and evens it out.

Presets: **Low** 16 steps, **Medium** 32, **High** 64 (plus 4 to 16 shadow steps). Off, it is one uniform branch.

**Insert > Display > Sun raycast (Reimagined):** Sun raycast, Quality, Sun pitch, Sun yaw, Ray intensity,
Scatter / fog, Shadow softness, Shadow tint (red / green / blue: the colour shade darkens toward; all 0 is plain dark
shadow) — live, in play and in Create mode. It only reads the finished picture: the game's
simulation, physics and the level thermometer are not touched.

Limits (screen space, no depth buffer at this point): the shafts come from bright parts of the picture, not from the
level's real geometry, and the pass also lies over the game's own HUD, which LBP3 draws into the same image. Off by
default (`lbppc.ini sun_raycast=0`; `sun_quality`, `sun_pitch`, `sun_yaw`, `sun_intensity`, `sun_scatter`,
`sun_shadow_softness`, `sun_shadow_tint=r,g,b`).

Performance is not yet measured on an RTX 3050; the cost scales with output pixels x steps (1440p Medium is about
120 M texture reads a frame).

## File overrides (`reimagined_mods`)

`src/runtime_file.c`. A regular file under `LBPPC_REIMAGINED_MODS` at the same path as in the game is read instead
of the update's or the game's (run.py sets it to `reimagined_mods` beside the data folder or beside the checkout:
`E:\LBP3 REIMAGINED\reimagined_mods`). Only files override; a folder there never hides the game's own listing.
Nothing on disk changes: delete the file to undo it. The log names the first 32 overrides read
(`Reimagined mods: <game path> -> <file>`).

Most LBP3 textures and materials sit inside `.farc` archives, loaded by hash: overriding one means replacing the
archive, or a loose file where the game loads it by path. Use mods offline (a changed file can make your game differ
from other players').

## Archived levels: on demand, in a capped cache

`tools/level_cache.py`, used by `server/windows/archive_proxy.py`, `tools/archive_import.py` and the launcher's
**Extras > Level cache** window (`launcher/level_cache_window.py`). Nothing is downloaded in bulk: a level's files are
fetched from the archive when the game asks for them (checked against their SHA-1) and kept in
`E:\LBP3 REIMAGINED\level_cache\` (`LBPPC_LEVEL_CACHE` moves it; Refresh's `dry.json` points there, rewritten on each
start; a server's older `<server>\archive` folder is moved in on its next start).

- **Cap:** default 5 GB (the window, or `python tools/level_cache.py cap <GB>`). Past it, the files used longest ago
  are deleted, never a pinned level's and never one used in the last 15 minutes; a deleted file is fetched again when
  next asked for.
- **Index:** `level_cache\level_index.sqlite`: imported levels (name, author, game), when each was last played,
  favourites. The private server's existing levels are added when the proxy starts (`sync`).
- **Pin for offline play:** all of a level's files now, kept through every clean-up.
- **Starter pack:** the archive's most hearted levels, imported, downloaded in full and pinned, up to about 1.5 GB (the
  cap is raised to hold it).
- Command line: `python tools/level_cache.py status | sync | cap | clean | list | search | history | pin | unpin |
  favourite | starter`.

## Loading tips

`scripts/loading_tips.py`: at every start, the game's own "Did you know" lines are read out of the player's copy (its
English text table) into `out/loading_tips.txt`, which the loading card shows (`LBPPC_REIMAGINED_TIPS`). Only their
keys are in the repository; entries longer than 240 characters (paragraphs, not tips) are left out. None found: the
card's own Reimagined tips.

## Save backups before every write

`src/runtime_savebackup.c`, called from `src/runtime_savedata.c`.

- Before a save directory is mounted for writing, it and its `.sce_sys` metadata are copied to
  `<user>\savedata_autobackups\<YYYYMMDD-HHMMSS>_<user id>_<save name>\` (for a named save file,
  `<user>\saves\<name>\savedata_autobackups\`).
- `memory.dat` (SaveDataMemory, written in place) is copied before it is written.
- The first write of each save in a session is always backed up; after that at most every 5 minutes per save.
- The newest **15** of each save are kept.
- `LBPPC_SAVE_AUTOBACKUP=0` off; `LBPPC_SAVE_AUTOBACKUP_KEEP` (1-100), `LBPPC_SAVE_AUTOBACKUP_MINUTES` (0-1440).

These sit beside run.py's backups before every start (`savedata_backups`, listed by the launcher's Restore). To
restore one of these: close the game and copy the backup's `data\` back over
`<savedata>\<user id>\<title>\<save name>\` (and `sce_sys\` over `<save name>.sce_sys\`).

The backups make a corrupted or softlocked profile recoverable; they don't change how the game writes its saves.
