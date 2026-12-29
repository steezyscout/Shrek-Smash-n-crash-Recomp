SHREK SMASH N' CRASH RACING - PC PORT PATCHER

This makes a Windows PC version of Shrek Smash n' Crash Racing from YOUR OWN copy of the GameCube game.
Nothing of the game is included here: the patcher reads your disc image and builds the port on your PC.

You need:
  - a 1:1 disc image (.iso) of the PAL GameCube version (game id G4IP52), unmodified
  - Windows 10 or 11, 64-bit, with a processor that has AVX: Intel Core from 2011 (2nd generation), AMD FX from 2011
    or other AMD from 2013. Some Pentium and Celeron models have no AVX, also newer ones.
    Recommended: a processor with AVX2 (Intel Core from 2013, AMD from 2015). The game runs faster on it.
  - about 2 GB of free disk space (the game folder takes about 1.3 GB, 1.5 GB after an update)
  - OpenGL 3.3 graphics

How to make it:
  1. Drag your .iso onto Patch.cmd (or start Patch.cmd and drag the .iso into its window, then press Enter).
  2. Wait: it copies the game files, recompiles the game code and compiles it (several minutes; the
     compiling step uses all your processor cores). Last it prepares the graphics for this PC's graphics card, so
     the first start does not have to. You can leave the PC alone meanwhile.
  3. The game is now in the folder "Shrek SnC PC" next to Patch.cmd. Start it with Play.cmd there.
     The disc image is not needed any more. You can move that folder anywhere.

Patch.cmd also takes the output folder as a second argument:  Patch.cmd "D:\Games\shrek.iso" "D:\Games\Shrek SnC PC"

The patcher makes the game for the processor of the PC it runs on. A game made on a PC with AVX2 does not start on an
older PC that has only AVX. For such a PC, run the patcher there, or add  --cpu avx  on your own PC:
  Patch.cmd "D:\Games\shrek.iso" "D:\Games\Shrek SnC old PC" --cpu avx
That version also runs on newer PCs, only slower. Both versions can play online together.

Updating to a newer version:
  Start Update.cmd in the game folder. It looks for the newest version on the project's GitHub page, downloads it
  (about 7 MB) and installs it. No disc image is needed and only the parts of the game that changed are compiled, so
  most updates take seconds; some take as long as the first time. Settings, saves and mods stay.
  Update.cmd goes online only when you start it. Without internet on that PC: download ShrekSnC_Update.zip from the
  GitHub page on another one and drag it onto Update.cmd.
  Update.cmd --undo  goes back to the version before the last update.
  Now and then an update needs a newer compiler. Update.cmd says so: then make the game again with the newest patcher
  into the same folder.  Patch.cmd "D:\Games\shrek.iso" "D:\Games\Shrek SnC PC"

Playing:
  - Keyboard: W = gas, S = brake / reverse, A / D = steer, N = attack, M = use item, Space = jump,
    Left Shift = look back, Esc = pause, C = X, I/J/K/L = C-stick, T/F/G/H = D-pad,
    Tab (hold) = fast forward. A gamepad works too.
  - Options > Video: framerate limit, widescreen, resolution, texture filtering. Options > Controls: remap keys / pad.
  - "Preparing graphics" with a bar at the start: the game does this once more after a new graphics card or
    driver, or when the folder was copied to another PC.
  - Your save game is memcard_a.raw in the game folder.
  - Play.cmd's own text lists command-line options.
  - Custom tracks and characters (for example made with the SnC Track Editor) go into the mods folder of the game:
    see mods\README.txt there.

Multiplayer (main menu > Multiplayer):
  Local  the usual split screen on one PC. The keyboard or controller that chooses the number of players is player 1;
         on the character select the others press Start or A (Enter or Space on the keyboard) to join, B to leave.
         Remap Controls has a Player row for each player's own controls.
  Host   opens your lobby, where the players who join are listed. Its "Game: LAN / Online" row says who can join:
         LAN = only players on your network (the line at the bottom shows this PC's address), Online = players over
         the internet too. Changing it asks Yes / No first.
  Join   lists the games hosted on your network: pick one. For a game over the internet pick Enter Address and type
         the host's address (Ctrl+V pastes; add :port if the host's port is not 7100).
  Every player must have the SAME VERSION of the port (start Update.cmd on every PC), made from the same PAL disc, and
  the same custom tracks in the mods folder (the lobby checks it). Up to 4 players. Every PC plays its own game, with its own save.
  When everyone is in, the host picks Start Game, then a game type and a track (or cup / arena) while the players
  wait in their lobby. Then everyone is on the same character select: each player picks their character (and a hat
  with Up / Down) on their own PC. Two players can pick the same character.
  In a race, Esc / Start opens the pause menu on YOUR screen only - the race goes on: Resume, Options (Video,
  Controls, Sound), Leave Race, Quit To Desktop. The host's Leave Race ends the race for everyone; a player's Leave
  Race takes only that player back to their lobby, and the others race on.
  After a race or a cup you stay together: the host picks what comes next while the players wait in their lobby
  ("The host is choosing the next race."), then everyone picks their character again.
  Between races a player can pick Leave in their lobby; the others play on. The host closes the game for everyone by
  going Back out of the game type screen. If the host leaves or the connection is lost, a message says why.
  Options > Video also has Show Ping (your ping in a corner of the screen during online games) and Online Tick Rate
  (the host's setting: how many times a second the host sends the karts).
  Over the internet: the HOST sets "Game: Online", forwards UDP port 7100 on their router to their PC (nobody else
  needs to) and tells the others their public address (from a "what is my IP" page).
  The HOST's Windows Firewall must let ShrekSnC.exe receive connections. Windows asks the first time you host, but
  its question can hide behind the game window. If nobody can join: Windows Security > Firewall & network
  protection > Allow an app through firewall > Change settings > Allow another app > ShrekSnC.exe in this folder,
  then tick Private (and Public if your network is set to public).
  If the host's internet connection has no public address of its own (phone hotspots, some mobile / fibre
  providers: the router's internet address differs from the "what is my IP" one), port forwarding cannot work:
  let another player host.
  Cannot connect? online_log.txt in the game folder lists what this PC sent and received, on both sides.
  Not in this version: more than 4 players, joining a game that has already started.

What is inside this patcher:
  patcher\python      the official Python 3.10.11 embeddable package (python.org) - runs the patch script
  patcher\scripts     the patch script and the game file tools
  patcher\recomp      DolRecomp (GPL-3) and the port's recompile settings
  patcher\toolchain   LLVM-MinGW (clang, lld, MinGW-w64 headers and libraries) to compile the game code
  patcher\lib         the port's runtime (compiled), SDL3, the speed profile for the compiler
  patcher\include     headers the recompiled code is compiled with
  patcher\files       files copied into the game folder (SDL3.dll, Dolphin's free DSP coefficient table, Play.cmd,
                      Update.cmd)
The game folder keeps these parts in its tools folder, for Update.cmd. Without them the game still plays, but do not
delete tools\python and tools\scripts: custom tracks and the port's menus need them.
Licences: see patcher\licenses.
