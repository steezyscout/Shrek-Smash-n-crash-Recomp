# SnC Track Editor

The level editor for the PC port. Plan and progress: `snc_pc/docs/LEVEL_EDITOR_PLAN.md`.

## Build
```
source toolchain/env.sh
cmake -S editor -B build_editor -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build_editor
```
Output: `build_editor/snc_editor.exe` and `SDL3.dll`. The editor uses the port's toolchain, SDL3, Dear ImGui and the shared
collision checks (`port/runtime/colcheck.c`).

## Game assets
The editor ships with none of the game's files. "Get game assets" asks for the player's PC port folder (the one the
ISO patcher made) and runs `tools/assetcache.py <port folder> <cache folder>`. A shipped editor will run a frozen
`tools/snc_assetcache.exe` next to the program instead. The download (`tools/make_editor_zip.py`, built with
`-DSNC_EDITOR_DEV_SRC=`) carries its own Python in `python/` and the scripts in `scripts/` (laid out as in the
repository: `scripts/editor/tools`, `scripts/tools`, `scripts/devtools`) and runs them from there. The cache is read-only output in `cache/` beside the program:
- `assets.txt` lists the assets;
- `meshes/*.sncm` hold simple meshes in game space;
- `thumbs/*.png` and `tex/` hold thumbnails and decoded textures.

## Making a track (Phase 1)
- **Road tool:** click the ground to place points in driving order, then click the first point to close the loop.
  Drag points to move them, click the road to add a point, press Delete to remove one. You can set each road's
  width, each point's height, the number of laps, and whether there's scenery.
- **Several roads:** New road starts another one (Delete road removes the one picked in the list). One closed road is
  the race route (laps, start, checkpoints); tick "Race route" on another closed road to make it that. A point placed
  on another road (or an open road's end dropped on one) lands on its centre line and joins the two: walls stop at
  the other road, verges flatten, heights meet. A road with both ends on the race route is another route on the
  racing line (a shortcut). Parts 8+ apart in height pass over / under each other (bridges). While an open road is
  being drawn, clicks add points to it; pick another road in the list to edit it.
- **Checks (right):** red problems stop Test and Export (no race route, too few points, lap length 500 to 6000
  units); warnings (steep parts, very tight bends, low bridges) and notes (roads meeting, bridges, other routes, dead
  ends, moved checkpoints) do not. Click a place to look at it. Drag the panel's left edge to resize it.
- **Test (F5):** `tools/trackbuild.py --fast` exports into `test_mods/<id>/` (only that track; `test_project.json`
  beside the program is the project it read). Then the PC port starts in its own window with:
  - `SNC_MODS=<test_mods>` and `SNC_QUICKRACE=<level>,race|tt,char=<n>`;
  - `SNC_MEMCARD=none` and `SNC_GFX=window`.
  
  The port's own pad support applies. Logs: `export_log.txt`, `test_game_log.txt`.
- **File > Export track:** the full export into a folder you pick (the PC port's `mods` folder is offered first).
- **Undo / redo:** Ctrl+Z / Ctrl+Y. Ctrl+S saves the project (a `.json` file, `projects/` offered first).

## Files beside the program
- `editor.ini`: the PC port folder.
- `cache/`: the asset cache.

## Test switches
- `--shot <png>`: a hidden window, rendered offscreen, the editor's own picture saved (no desktop capture).
- `--frames n`: how many frames before the shot.
- `--cache <dir>`, `--port <dir>`: other folders.
- `--select <asset id>`: show and focus that object.
- `--cat <n>`: the library category.
- `--build`: read the assets at start.
- `--project <file>`: open that project.
- `--tool <n>`: the active tool (1 = Road, 3 = Objects).
- `--test`: Test at start. With `--shot`, the game runs headless instead: 2400 fields, frames into `test_frames/`,
  `SNC_QRLOG`.

Example:
```
build_editor/snc_editor.exe --port ..\snc_patcher\test_out_online_Z --cache trial\editor\cache_z --select m_destplanter1 --shot shot.png
```
