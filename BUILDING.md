# Building from source

Players don't need this: the patcher in the [releases](https://github.com/steezyscout/Shrek-Smash-n-crash-Recomp/releases)
builds everything on their PC. This page is for working on the port itself and for making the patcher.

Everything runs from a **bash** shell (Git Bash works) in the repository folder, on Windows 10/11 x64.

## 1. What to install

| What | Where it goes |
|---|---|
| [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw/releases) (ucrt, x86_64 host; the port uses 20261104) | `toolchain/llvm-mingw/` (so that `toolchain/llvm-mingw/bin/clang.exe` exists) |
| [CMake](https://cmake.org/download/) 3.25 or newer | `toolchain/cmake/` (or anywhere on PATH) |
| [Ninja](https://ninja-build.org/) | on PATH (`pip install ninja` works) |
| [SDL3](https://github.com/libsdl-org/SDL/releases) 3.4.20, the `SDL3-devel-3.4.20-mingw` package | `toolchain/SDL3-3.4.20/` |
| [Python](https://www.python.org/) 3.10 with [Pillow](https://pypi.org/project/pillow/) | on PATH |
| For the patcher only: the [Python 3.10.11 embeddable package](https://www.python.org/ftp/python/3.10.11/python-3.10.11-embed-amd64.zip) (MD5 `f1c0538b060e03cbb697ab3581cb73bc`) | `thirdparty/python_embed_dl/` |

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
bash trial/pgo_player.sh        # trains the speed profile (and builds the offline player build -> build_player/)
bash trial/build_online.sh      # THE game build (online lobby included) with that profile -> build_online/
bash trial/build_online_avx.sh  # the same for processors with only AVX -> build_online_avx/ (after build_online.sh)
```

- `tools/regen.sh` recompiles `orig/main.dol` into C under `trial/dolrecomp_player/generated` (generated from your
  disc: never commit it). The inputs are in `trial/`: entry points, function starts, hooks (game functions the
  runtime takes over) and small patches.
- `trial/pgo_player.sh` builds an instrumented program, plays a short scripted run (boot, menus, a time trial),
  then builds `build_player/snc_harness.exe` with that profile and runs the 12 self-tests.
- A build without the profile: `cmake -S port -B build_player -G Ninja -DCMAKE_BUILD_TYPE=Release -DSNC_PLAYER=ON
  -DSNC_GENERATED=$(pwd)/trial/dolrecomp_player/generated` then `cmake --build build_player`.
- Run it: `./build_player/snc_harness.exe orig/main.dol boot 100000000000000` with `SNC_GFX=window` set
  (the patcher's `Play.cmd` shows the other options).

CMake options: `SNC_PLAYER` (a player build), `SNC_ONLINE` (with the online lobby: the patcher's build), `SNC_PGO`
(`gen` / `use`), `SNC_CPU` (`v3`, the default, needs AVX2 and FMA; `avx` for older processors: same
results, `port/runtime/snc_fma.h` replaces the FMA instruction), `SNC_ARCH` (another `-march` for `v3`). Without `SNC_PLAYER` you get the developer build,
which has the SnC tool (F1 panel: collision, triggers, camera, photo mode) built in.

## 5. The patcher

`python tools/make_update.py <patcher folder> ShrekSnC_Update.zip` makes the small update from it (`make_release_zips.py`
does both). A finished game folder keeps the patcher in `tools/`; `Update.cmd` (`tools/patcher/update.py`) downloads the
newest release's `ShrekSnC_Update.zip`, checks it and runs its `patch.py --update`. Compiled chunks are reused by a hash
of their C, the headers, the flags, the speed profile and the compiler: retraining the profile (`pgo_player.sh`) or
changing `snc_cpu.h` makes every player compile everything again.

```bash
python tools/make_patcher.py            # -> ../snc_patcher/ShrekSnC_Patcher (from build_online + build_online_avx; --no-avx: AVX2 only)
```

Since 1.1.0 there is one game build: single player, split screen and online play. The patcher holds DolRecomp, the recompile settings, the runtime as prebuilt objects, the compiler kit cut down to
x86-64, the embeddable Python with the patch script and the game-file tools, and the licences. It refuses to write
any game data (the main.dol, generated C, chunks, the Packfile, movies, disc images). On the player's PC,
`tools/patcher/patch.py` checks the disc (game id and main.dol SHA-1), imports it, recompiles, compiles and links.

## 6. The track editor

```bash
source toolchain/env.sh
cmake -S editor -B build_editor -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build_editor
```

A development build runs its scripts (`editor/tools`, `tools`, `devtools`) from this folder with the `python` on
PATH (3.10 with Pillow). `python tools/make_editor_zip.py <public source tree> <out folder>` builds the download from
the public source tree: the program, SDL3, the embeddable Python with Pillow (taken from a made patcher) and the
scripts it runs, then checks the zip like the patcher zips. See `editor/README.md`.

## 7. The public source tree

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
