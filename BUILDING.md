# Building from source

Players don't need this: the patchers in the [releases](https://github.com/steezyscout/Shrek-Smash-n-crash-Recomp/releases)
build everything on their PC. This page is for working on the port itself and for making the patchers.

Everything runs from a **bash** shell (Git Bash works) in the repository folder, on Windows 10/11 x64.

## 1. What to install

| What | Where it goes |
|---|---|
| [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw/releases) (ucrt, x86_64 host; the port uses 20261104) | `toolchain/llvm-mingw/` (so that `toolchain/llvm-mingw/bin/clang.exe` exists) |
| [CMake](https://cmake.org/download/) 3.25 or newer | `toolchain/cmake/` (or anywhere on PATH) |
| [Ninja](https://ninja-build.org/) | on PATH (`pip install ninja` works) |
| [SDL3](https://github.com/libsdl-org/SDL/releases) 3.4.20, the `SDL3-devel-3.4.20-mingw` package | `toolchain/SDL3-3.4.20/` |
| [Python](https://www.python.org/) 3.10 with [Pillow](https://pypi.org/project/pillow/) | on PATH |
| For the patchers only: the [Python 3.10.11 embeddable package](https://www.python.org/ftp/python/3.10.11/python-3.10.11-embed-amd64.zip) (MD5 `f1c0538b060e03cbb697ab3581cb73bc`) | `thirdparty/python_embed_dl/` |

`source toolchain/env.sh` puts the compiler and CMake first on PATH (every script below does it itself).

## 2. Your game

Import your own PAL disc image (G4IP52) once; nothing in it is changed:

```bash
python tools/import_game.py "path/to/your.iso"          # -> game/ (the port reads the game from here)
mkdir -p orig && cp game/sys/main.dol orig/main.dol      # the recompiler's input
```

`game/` and `orig/` hold the game's own files: they are in `.gitignore` and must never be committed or shared.

## 3. The recompiler

```bash
source toolchain/env.sh
cmake -S thirdparty/DolRecomp -B thirdparty/DolRecomp/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build thirdparty/DolRecomp/build --target dolrecomp
```

`thirdparty/DolRecomp` is DolRecomp with the port's changes already in it; `SNC_CHANGES.diff` lists them against
the upstream commit named at its top.

## 4. The game

```bash
bash tools/regen.sh trial/dolrecomp_player trial/dolrecomp_patches.txt trial/dolrecomp_hooks_player.txt
bash trial/pgo_player.sh        # player build, trained with profile-guided optimisation -> build_player/
bash trial/build_online.sh      # the online player build -> build_online/
```

- `tools/regen.sh` recompiles `orig/main.dol` into C under `trial/dolrecomp_player/generated` (generated from your
  disc: never commit it). The inputs are in `trial/`: entry points, function starts, hooks (game functions the
  runtime takes over) and small patches.
- `trial/pgo_player.sh` builds an instrumented program, plays a short scripted run (boot, menus, a time trial),
  then builds `build_player/snc_harness.exe` with that profile and runs the 12 self-tests.
- A build without the profile: `cmake -S port -B build_player -G Ninja -DCMAKE_BUILD_TYPE=Release -DSNC_PLAYER=ON
  -DSNC_GENERATED=$(pwd)/trial/dolrecomp_player/generated` then `cmake --build build_player`.
- Run it: `./build_player/snc_harness.exe orig/main.dol boot 100000000000000` with `SNC_GFX=window` set
  (the patchers' `Play.cmd` shows the other options).

CMake options: `SNC_PLAYER` (the build the patchers make), `SNC_ONLINE` (with the online lobby), `SNC_PGO`
(`gen` / `use`), `SNC_ARCH` (default `x86-64-v3`, needs AVX2). Without `SNC_PLAYER` you get the developer build,
which has the SnC tool (F1 panel: collision, triggers, camera, photo mode) built in.

## 5. The patchers

```bash
python tools/make_patcher.py            # -> ../snc_patcher/ShrekSnC_Patcher
python tools/make_patcher.py --online   # -> ../snc_patcher/ShrekSnC_Online_Patcher
```

A patcher holds DolRecomp, the recompile settings, the runtime as prebuilt objects, the compiler kit cut down to
x86-64, the embeddable Python with the patch script and the game-file tools, and the licences. It refuses to write
any game data (the main.dol, generated C, chunks, the Packfile, movies, disc images). On the player's PC,
`tools/patcher/patch.py` checks the disc (game id and main.dol SHA-1), imports it, recompiles, compiles and links.

## 6. The public source tree

`python tools/make_release_src.py <folder>` copies this repository from the developer's working folder (an
allowlist: no game data, builds, saves, logs, developer-only test tools) and checks the result for personal paths,
decompiler-style names and copies of game files. `python tools/make_release_src.py --check <folder>` runs only the
checks (also useful on an unpacked release zip).

## Layout

| Folder | What |
|---|---|
| `port/runtime` | the runtime: CPU glue, hardware (video, DSP / audio, disc, memory card, serial / pads), the renderer, menus drawn by the port, online play, mods |
| `port/CMakeLists.txt` | the build |
| `trial/` | the recompiler's inputs and the player / online build scripts |
| `tools/` | recompile helpers, the patcher maker and patch script, the game import, the mods / menu pack builder |
| `devtools/` | game file readers and writers the pack builder uses (disc, archive, textures, models, clips) |
| `thirdparty/` | DolRecomp (GPL-3) and Dear ImGui (MIT) |
| `sys/dsp_coef.bin` | Dolphin's free DSP coefficient table (GPL-2.0-or-later) |
| `docs/` | the project page (GitHub Pages) |
