# Shrek Smash n' Crash Racing – PC Recomp

Development is currently on pause

An **unofficial** Windows PC port of the GameCube game *Shrek Smash n' Crash Racing* (PAL, game id `G4IP52`),
made by static recompilation. The game's PowerPC code is translated to C on **your own PC** from **your own disc
image**, then compiled together with this project's runtime (graphics, sound, input, online play).

**No game code, graphics, sound or other game data is in this repository or in the downloads.** You need your own
copy of the PAL GameCube game.

> Unofficial fan project. Not affiliated with, endorsed or sponsored by DreamWorks Animation, Activision, Nintendo
> or Torus Games. *Shrek* and all related names are trademarks of their owners. This project contains none of their
> code or assets.

## What you get

- The full game running natively on Windows, from your own disc
- High refresh rates, Resolution scaling, widescreen, anisotropic texture filtering
- Faster load times (enabled in video settings)
- Remap page in the game's own Options menu
- Fast forward (hold Tab)
- Split screen, and **online play**: host or join games over your network or the internet, up to 4 players
- A `mods` folder for drop-in add-ons (tracks and characters)
- **Track editor** (separate download, work in progress): build your own tracks and test-drive them in the game

## Downloads

Get them from the [latest release](https://github.com/steezyscout/Shrek-Smash-n-crash-Recomp/releases/latest):

| Download | What it is |
|---|---|
| `ShrekSnC_Patcher.zip` | Makes the PC port from your disc image: single player, split screen and online play |
| `ShrekSnC_Track_Editor.zip` | The track editor (work in progress): needs a game made with the patcher |

## Requirements

- A 1:1 disc image (`.iso`) of the **PAL** GameCube version, game id **G4IP52**, unmodified. Other versions
  (USA, other regions, modified images) are refused.
- Windows 10 or 11, 64-bit
- A processor with AVX (Intel and AMD from 2011 onwards; some Pentium and Celeron models have none). AVX2 (Intel from
  2013, AMD from 2015) is recommended: without it the patcher makes a version for older processors that may run slower
- Graphics with OpenGL 3.3
- About 2 GB of free disk space (the game folder takes about 1.3 GB, 1.5 GB after an update)

## Install

1. Download `ShrekSnC_Patcher.zip` and unpack it into its own folder (a short path such as `C:\Games\SnC` is best).
2. Drag your `.iso` onto **Patch.cmd** (or start Patch.cmd, drag the `.iso` into its window and press Enter).
3. Wait a few minutes. The patcher checks the disc image, copies the game files out of it, recompiles the game code
   and compiles it with the compiler that comes with the patcher. It uses all your processor cores.
4. Your game is now in the folder **Shrek SnC PC** next to Patch.cmd. Start it with
   **Play.cmd** in that folder. The disc image is no longer needed, and you can move the folder anywhere.

Your save game is `memcard_a.raw` in the game folder. Video and control settings are in the game's Options menu
and are saved to `settings.txt`.

## Update

Start **Update.cmd** in the game folder. It downloads the newest version from this page (about 7 MB) and installs it: no
disc image, and usually only seconds of compiling. Settings, saves and mods stay. `Update.cmd --undo` goes back to the
version before. Without internet on that PC, drag a downloaded `ShrekSnC_Update.zip` onto Update.cmd. Games made with
1.4.0 or older have no Update.cmd: make the game once more with the newest patcher.

## Split screen

Main menu > **Multiplayer** > **Local**. The keyboard or controller that chooses the number of players is player 1. On
the character select the others press **Start** or **A** (Enter or Space on the keyboard) to join, and **B** or Back to
leave. Options > Controls > Remap Controls has a **Player** row for each player's own controls.

## Online play

Main menu > **Multiplayer**: **Local** is split screen on one PC, **Host** and **Join** play online. **Every player
must have the same version of the game** (run `Update.cmd` on every PC), made from the same PAL disc, and have the
same custom tracks in their `mods` folder: the lobby checks this.

- **LAN**: one player hosts (main menu > Multiplayer > Host), the others pick the game from the LAN list.
- **Over the internet**: the host forwards **UDP port 7100** on their router to their PC and tells the others their
  public address; the others use **Join** and type (or paste with Ctrl+V) that address.
- **Firewall**: the host's Windows Firewall must let `ShrekSnC.exe` receive connections. Windows asks the first
  time you host, but its question can hide behind the game window. If nobody can join: Windows Security >
  Firewall & network protection > Allow an app through firewall > Allow another app > `ShrekSnC.exe`.
- **Mobile internet, phone hotspots and some fibre providers (CGNAT)**: if your router's internet address is not the
  same as the one a "what is my IP" page shows, port forwarding cannot work on your side. Let another player host.
- Cannot connect? `online_log.txt` in the game folder lists what was sent and received, on both PCs.

## Known issues / Notes
Offline:
- Vsync options are worded poorly

Online:
- Flickering Boot on Swamp
- Small jittering during race countdown on clients
- In online, the clients often throw 2 throwables items instead of one. One despawns as the server creates it's own.
- Picking hats makes loading screen infinite

Track Editor:
- Odd word choices or excessive information on some editor settings
- Editor lighting does not fully represent the look of during race

## Track editor (work in progress)

The track editor is an early beta: things may change or break, and tracks saved now may need fixing in a later
version. It contains no game files – it reads them from the game folder the patcher made.

1. Unpack `ShrekSnC_Track_Editor.zip` into its own folder (not inside the game folder) and start `snc_editor.exe`.
2. Press **Get game assets...** and pick your patched game folder (the one with `ShrekSnC.exe`). The first time
   takes a minute or two; your game folder is only read, never changed.
3. Draw a road (click the ground to place points in driving order, then click the first point to close the loop),
   add scenery, ramps, hazards and more, and press **Test (F5)**: the game starts straight into a race on your track.
4. **File > Export track...** puts the finished track into the game's `mods` folder, so it shows up in the game.

Importing `.fbx`, `.dae` and other model formats uses your own [Blender](https://www.blender.org/) if it is
installed (`.obj`, `.gltf` and `.glb` work without it). Please attach `export_log.txt` and `test_game_log.txt`
(next to `snc_editor.exe`) to bug reports.

## Troubleshooting

- *"This is not the PAL disc ..."* or *"The game code on this disc image is not the one the port was made for"*:
  only the unmodified PAL image (G4IP52) works.
- The patcher says the processor has no AVX: the port needs a processor with AVX.
- The game does not start on another, older PC: a game folder made on a PC with AVX2 needs AVX2. Run the patcher on
  the older PC, or use `Patch.cmd <disc image> --cpu avx`.
- The online game closes or stops: `port_log.txt` and `online_log.txt` in the game folder say why. Please include
  them when you report a problem on the
  [issue tracker](https://github.com/steezyscout/Shrek-Smash-n-crash-Recomp/issues).

## How it works

1. **DolRecomp** (a GameCube/Wii static recompiler, GPL-3) turns the game's `main.dol` into C, using this project's
   lists of entry points, hooks and small patches (`trial/`).
2. The C is compiled with **clang** (LLVM-MinGW) and linked with the port's **runtime** (`port/runtime`): the
   console's hardware written for PC – graphics on OpenGL, the DSP and audio mixer, disc and memory card as files,
   input through SDL3 – plus the port's own additions (video options, remapping, online play, drop-in mods).
3. The patchers do steps 1 and 2 on the player's PC, so the game's code is only ever on the machine of someone who
   owns the disc.

Building it yourself, and making the patchers: see [BUILDING.md](BUILDING.md).

## Licence

This project is licensed under the **GNU General Public License v3.0** ([LICENSE](LICENSE)): the program links
DolRecomp's CPU core, which is GPL-3. Third-party parts keep their own licences: see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Credits

- [DolRecomp](https://github.com/ExpansionPak/DolRecomp) by ExpansionPak and contributors – the recompiler
- [Dolphin](https://dolphin-emu.org/) – the reference for how the GameCube hardware behaves, and its free DSP
  coefficient table
- [SDL3](https://libsdl.org/), [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw),
  [Python](https://www.python.org/), [Pillow](https://python-pillow.org/), [tomlc17](https://github.com/cktan/tomlc17)
- Torus Games, DreamWorks Animation and Activision for the original game

### How this was made (AI disclosure)

This port was built by its author together with **Claude** (Anthropic's AI model, used through Claude Code): most of
the runtime, tools and documentation were written by Claude under the author's direction, and tested by the author
in the game. No AI-generated art, sound or music is included.
