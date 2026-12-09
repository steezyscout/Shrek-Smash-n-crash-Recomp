# Changelog

Versions follow [semantic versioning](https://semver.org/). Every release supports one game version: the PAL
GameCube release, game id G4IP52.

## 1.2.0 – 2026-12-09

Game (`ShrekSnC_Patcher`):

- **Fixed:** a freeze in custom tracks when a racer respawned on top of another kart. Respawns now pick a free spot,
  and a racer whose position breaks is respawned instead of hanging the game.
- **Computer racers on custom tracks:**
  - They take racing-line splits as often as the track says.
  - They drive more loosely where the track asks for it.
  - They get round loops (the game's own loop pieces too).
  - They no longer get stuck on drawbridges.
  - When stuck while still moving, they plan their way again instead of respawning.
- **Added:** custom tracks can have their own surfaces (any top speed and grip).
- **Online:** everyone needs 1.2.0 (1.1.0 games can't join 1.2.0 games). Make your game again with the new patcher;
  `memcard_a.raw` and `settings.txt` can be copied from the old game folder.

Track editor (`ShrekSnC_Track_Editor`, still work in progress):

- **Added:**
  - Racing line:
    - Splits, with how often computer racers take each one, and an arrow showing their direction.
    - A Looseness slider: a band shows how far from the line the computer racers may drive.
    - Ctrl+click or Ctrl+drag a box to pick several racing-line and split points and change them together.
    - Points can sit on objects (loops, ramps, shapes); split points have move arrows.
  - Ground:
    - Grid size per area (5, 10 or 20).
    - Scenery, Texture and Surface brushes.
    - Custom surfaces (speed 0–200 %, grip 0–100 %).
  - Texture width and length (linked or separate) on roads, pits, zones, paths, shapes and the ground.
  - Hazards panel with copy / paste; zones and pits redone (round, square or custom pits with walls, bottom and fog).
  - Boost and launch pads can tip up or down, and show an arrow for their direction.
  - Road tool: click a road's centre line to add a point there.
  - The camera position is saved with the track.
- **Changed:**
  - Splits are drawn as the computer racers drive them.
  - Ground can now be raised past a road's open end under a bridge.
  - Respawn points inside lava are left out of the track.
  - The racing line follows drawbridges.
- **Removed:**
  - The Ground grid drop-down (replaced by Grid size).
  - The racing line's "Pen: click to add points" switch: clicking the line adds a point, and "New line (Pen)" stays.
  - "Fork" is now called "Split".

## 1.1.0 – 2026-12-08

- **One game download**: `ShrekSnC_Patcher` now makes the one game build with everything – single player, split
  screen (Multiplayer > Local) and online play (Multiplayer > Host / Join). The separate online patcher is gone.
  The game folder is called `Shrek SnC PC` and has a `mods` folder for tracks and characters.
- New download: `ShrekSnC_Track_Editor` – the track editor, **work in progress (beta)**. Roads, ramps, loops and
  bridges, ground painting and terrain, scenery and buildings from the game, hazards, moving parts and levers, the
  AI's racing line, respawn points, sky, fog and music, and a one-click test drive in the game. It carries no game
  files and reads them from your patched game folder.
- Custom tracks can have their own respawn points and respawn surfaces.
- Fast Loading now also runs unlimited while a race level loads.
- Online: every player needs 1.1.0 (games made with 1.0.0 can't join 1.1.0 games). Make your game again with the
  new patcher; your save (`memcard_a.raw`) and `settings.txt` can be copied over from the old game folder.

## 1.0.0 – 2026-12-06

First public release.

- `ShrekSnC_Patcher`: makes the PC port from your own PAL disc image (offline play, split screen)
- `ShrekSnC_Online_Patcher`: the same with online play (LAN and internet, up to 4 players; host lobby, shared
  character select, staying together between races)
- Video options in the game's own menu: refresh rate (high refresh rates supported), widescreen, resolution scale,
  texture filtering, borderless fullscreen, FPS counter
- Keyboard and controller remapping in Options and in the pause menu
- Fast forward (hold Tab), savestates (F5), fast loading
- Drop-in `mods` folder for tracks and characters (packs are built from your own game files at start)
- Race AI follows loops, gates and new routes in custom tracks
