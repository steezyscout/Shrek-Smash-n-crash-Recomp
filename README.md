# Shrek Smash n' Crash Racing – PC Recomp

An **unofficial** Windows PC port of the GameCube game *Shrek Smash n' Crash Racing* (PAL, game id `G4IP52`),
made by static recompilation. The game's PowerPC code is translated to C on **your own PC** from **your own disc
image**, then compiled together with this project's runtime (graphics, sound, input, online play).

**No game code, graphics, sound or other game data is in this repository or in the downloads.** You need your own
copy of the PAL GameCube game.

Project page: https://steezyscout.github.io/Shrek-Smash-n-crash-Recomp/

> Unofficial fan project. Not affiliated with, endorsed or sponsored by DreamWorks Animation, Activision, Nintendo
> or Torus Games. *Shrek* and all related names are trademarks of their owners. This project contains none of their
> code or assets.

## What you get

- The full game running natively on Windows, from your own disc
- High refresh rates (the game logic stays at 60 ticks a second; drawing follows your monitor), resolution
  scaling, widescreen, anisotropic texture filtering
- Keyboard and gamepad, with a remap page in the game's own Options menu
- Fast forward (hold Tab)
- **Online play** (separate download): host or join games over your network or the internet, up to 4 players
- A `mods` folder for drop-in add-ons (tracks and characters made with the upcoming track editor)

## Downloads

Get them from the [latest release](https://github.com/steezyscout/Shrek-Smash-n-crash-Recomp/releases/latest):

| Download | What it is |
|---|---|
| `ShrekSnC_Patcher.zip` | Makes the PC port from your disc image (offline play, split screen) |
| `ShrekSnC_Online_Patcher.zip` | The same, with online play (every player needs this same patcher) |

## Requirements

- A 1:1 disc image (`.iso`) of the **PAL** GameCube version, game id **G4IP52**, unmodified. Other versions
  (USA, other regions, modified images) are refused.
- Windows 10 or 11, 64-bit
- A processor with AVX2 (Intel from 2013, AMD from 2015 onwards)
- Graphics with OpenGL 3.3
- About 2 GB of free disk space while patching (about 0.9 GB afterwards)

## Install

1. Download a patcher zip and unpack it into its own folder (a short path such as `C:\Games\SnC` is best).
2. Drag your `.iso` onto **Patch.cmd** (or start Patch.cmd, drag the `.iso` into its window and press Enter).
3. Wait a few minutes. The patcher checks the disc image, copies the game files out of it, recompiles the game code
   and compiles it with the compiler that comes with the patcher. It uses all your processor cores.
4. Your game is now in the folder **Shrek SnC PC** (or **Shrek SnC PC Online**) next to Patch.cmd. Start it with
   **Play.cmd** in that folder. The disc image is no longer needed, and you can move the folder anywhere.

Your save game is `memcard_a.raw` in the game folder. Video and control settings are in the game's Options menu
and are saved to `settings.txt`.

## Online play

Use the online patcher. **Every player must make their game with the same online patcher release** from the same
PAL disc: the lobby checks this.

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
- Shrek Doesn't alternate between 2 voice lines when going fast
- Fast Loading option isn't taking advantage of Uncapped Framerate
- Vsync options are worded poorly
- Forgot to test local split-screen so it might have problems between 2 input devices
- Party hat is selected on character select

Online:
- Flickering Boot on Swamp
- Small jittering during race countdown on clients
- There was an old bug on high ping where throwable items would duplicate. Needs more testing

Track Editor:
- Odd word choices or excessive information on some editor settings
- Entities when scaled up (Trolls etc) don't have all the parts scaled up so their weapons and eyeballs are misplaced
- Stitching tool is unreliable when used on a road piece from backside
- Editor lighting does not fully represent the look of during race

## Troubleshooting

- *"This is not the PAL disc ..."* or *"The game code on this disc image is not the one the port was made for"*:
  only the unmodified PAL image (G4IP52) works.
- *"This PC's processor has no AVX2"*: the port needs a processor with AVX2.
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
