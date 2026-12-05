@echo off
rem Shrek Smash n' Crash Racing - PC port (made from your own disc image by the patcher).
rem Keys (defaults; Options > Controls remaps them): W = gas, S = brake, A / D = steer, N = attack, M = use item, Space = jump,
rem       Left Shift = look back, Esc = pause, C = X, I/J/K/L = C-stick, T/F/G/H = D-pad, Tab (hold) = fast forward.
rem       A connected gamepad works too.
rem Video settings: in the game, Options > Video (saved to settings.txt here). The arguments below override them.
rem Optional arguments, in order (each needs the ones before it; 0 = leave at the default):
rem   1. display refresh rate in Hz (default 60)
rem   2. resolution scale 1-8 (default 1 = 640x480)
rem   3. widescreen aspect: 16:9, 16:10, 21:9 ... (default 0 = 4:3)
rem   4. anisotropic texture filtering 2-16 (default 0 = the game's own filtering)
rem e.g.  Play.cmd 144 3 16:9 16   (144 Hz, 3x resolution, 16:9, 16x anisotropic).
rem The window can be resized; the picture keeps its aspect.
rem F5 saves a savestate into states\ (f5_001.snap, f5_002.snap, ...).
rem The game's logic stays at 60 ticks/s; at a higher rate it draws (and reads the pad) that many times a second.
cd /d "%~dp0"
set SNC_GFX=window
if not "%~1"=="" if not "%~1"=="0" set SNC_VI_HZ=%~1
if not "%~2"=="" if not "%~2"=="0" set SNC_RES=%~2
if not "%~3"=="" if not "%~3"=="0" set SNC_WIDE=%~3
if not "%~4"=="" if not "%~4"=="0" set SNC_ANISO=%~4
ShrekSnC.exe game\sys\main.dol boot 100000000000000
