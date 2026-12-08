# Third-party notices

The port's own code (everything not listed below) is licensed under the GNU General Public License v3.0, see
[LICENSE](LICENSE). The parts below keep their own licences. The full licence texts are in the folders named, and
in `patcher/licenses` inside the patcher download (`licenses` in the track editor download).

| Part | Where | Licence | In the downloads |
|---|---|---|---|
| [DolRecomp](https://github.com/ExpansionPak/DolRecomp) (recompiler and CPU core) | `thirdparty/DolRecomp` (with our changes, listed in `SNC_CHANGES.diff`) | GPL-3.0 | `dolrecomp.exe`, `libdr_cpu.a`, linked into `ShrekSnC.exe` |
| [tomlc17](https://github.com/cktan/tomlc17) | `thirdparty/DolRecomp/extern/tomlc17` | MIT | inside `dolrecomp.exe` |
| [Dear ImGui](https://github.com/ocornut/imgui) 1.91.8 | `thirdparty/imgui` | MIT | inside `snc_editor.exe` (track editor) |
| [SDL3](https://libsdl.org/) 3.4.20 | not in the repository: download it (BUILDING.md) | zlib | `SDL3.dll`, `libSDL3.dll.a` (patcher and track editor) |
| [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw) (clang, lld, LLVM) | not in the repository | Apache-2.0 with LLVM Exceptions | `patcher/toolchain` (compiler) |
| [MinGW-w64](https://www.mingw-w64.org/) headers and runtime | part of LLVM-MinGW | Zope Public License 2.1, public domain and other permissive licences ([COPYING.MinGW-w64-runtime](https://github.com/mingw-w64/mingw-w64/tree/master/COPYING.MinGW-w64-runtime)) | `patcher/toolchain`, linked into `ShrekSnC.exe` |
| [Python](https://www.python.org/) 3.10.11 embeddable package | not in the repository | PSF License | `patcher/python` (runs the patch script), `python` in the track editor |
| [Pillow](https://python-pillow.org/) | not in the repository | MIT-CMU (HPND) | `patcher/python/PIL`, `python/PIL` in the track editor |
| [Dolphin](https://dolphin-emu.org/) free DSP coefficient table | `sys/dsp_coef.bin` | GPL-2.0-or-later | `sys/dsp_coef.bin` |

## Dolphin

Many parts of the runtime (`port/runtime`: the DSP and AX audio, GX graphics, disc, EXI, serial and video
interfaces, the paired-single and floating-point rules) were written after the behaviour of the
[Dolphin](https://github.com/dolphin-emu/dolphin) GameCube/Wii emulator, which is licensed under the GNU General Public
License version 2 or (at your option) any later version. The port as a whole is distributed under GPL-3.0.

## The game

*Shrek Smash n' Crash Racing* is © its rights holders (DreamWorks Animation, Activision, developed by Torus Games).
None of its code or data is part of this project. The patcher reads the player's own disc image and builds the port
on the player's PC; it refuses any image that is not the unmodified PAL release (G4IP52).
