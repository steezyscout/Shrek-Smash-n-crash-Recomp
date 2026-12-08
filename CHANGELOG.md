# Changelog

Versions follow [semantic versioning](https://semver.org/). Every release supports one game version: the PAL
GameCube release, game id G4IP52.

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
