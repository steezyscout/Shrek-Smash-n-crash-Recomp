SHREK SMASH N' CRASH RACING - PC PORT PATCHER

This makes a Windows PC version of Shrek Smash n' Crash Racing from YOUR OWN copy of the GameCube game.
Nothing of the game is included here: the patcher reads your disc image and builds the port on your PC.

You need:
  - a 1:1 disc image (.iso) of the PAL GameCube version (game id G4IP52), unmodified
  - Windows 10 or 11, 64-bit, with a processor that has AVX2 (Intel 2013+ / AMD 2015+)
  - about 2 GB of free disk space while patching (about 0.8 GB afterwards)
  - OpenGL 3.3 graphics

How to make it:
  1. Drag your .iso onto Patch.cmd (or start Patch.cmd and drag the .iso into its window, then press Enter).
  2. Wait: it copies the game files, recompiles the game code and compiles it (several minutes; the
     compiling step uses all your processor cores).
  3. The game is now in the folder "Shrek SnC PC" next to Patch.cmd. Start it with Play.cmd there.
     The disc image is not needed any more. You can move that folder anywhere.

Patch.cmd also takes the output folder as a second argument:  Patch.cmd "D:\Games\shrek.iso" "D:\Games\Shrek SnC PC"

Playing:
  - Keyboard: W = gas, S = brake / reverse, A / D = steer, N = attack, M = use item, Space = jump,
    Left Shift = look back, Esc = pause, C = X, I/J/K/L = C-stick, T/F/G/H = D-pad,
    Tab (hold) = fast forward. A gamepad works too.
  - Options > Video: refresh rate, widescreen, resolution, texture filtering. Options > Controls: remap keys / pad.
  - Your save game is memcard_a.raw in the game folder.
  - Play.cmd's own text lists command-line options.

What is inside this patcher:
  patcher\python      the official Python 3.10.11 embeddable package (python.org) - runs the patch script
  patcher\scripts     the patch script and the game file tools
  patcher\recomp      DolRecomp (GPL-3) and the port's recompile settings
  patcher\toolchain   LLVM-MinGW (clang, lld, MinGW-w64 headers and libraries) to compile the game code
  patcher\lib         the port's runtime (compiled), SDL3, the speed profile for the compiler
  patcher\include     headers the recompiled code is compiled with
  patcher\files       files copied into the game folder (SDL3.dll, Dolphin's free DSP coefficient table, Play.cmd)
Licences: see patcher\licenses.
