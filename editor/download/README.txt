SnC Track Editor - WORK IN PROGRESS (beta)
==========================================

Make your own race tracks for the Shrek Smash n' Crash Racing PC port, then drive them in the game.

This is an early build. Things may change, break, or be missing, and tracks saved now may need fixing in a later
version. Please report problems on the project's GitHub page (Issues tab).


What you need
-------------
- Windows 10 or 11 (64-bit) and a graphics card with OpenGL 3.3.
- The PC port, made with ShrekSnC_Patcher from YOUR OWN PAL GameCube disc image (G4IP52). The editor contains no
  game files: it reads them from your patched game folder.
- Optional: Blender (for importing .fbx / .dae and other model formats; .obj, .gltf and .glb work without it).


Start
-----
1. Unzip this folder anywhere you like (not inside the game folder).
2. Run snc_editor.exe.
3. Press "Get game assets..." and pick the folder the ISO patcher made (the one with ShrekSnC.exe in it).
   The first time this takes a few minutes: the editor reads the game's models and textures into cache\ beside
   itself. Your game folder is only read, never changed.
4. Draw a road: click the ground to place points in driving order, then click the first point to close the loop.
5. Press Test (F5): the game opens in its own window, straight into a race on your track.
6. Ctrl+S saves the project (projects\ is offered first).
   File > Export track... puts the finished track into the game's mods folder, so it shows up in the game.

The Checks list on the right shows what stops a test (red) and what is only a warning.


Files beside the program
------------------------
editor.ini        your settings (the game folder)
cache\            the game assets the editor read (delete it to read them again)
projects\         your saved tracks (.json)
test_mods\        the track the last Test used
*_log.txt         logs; please attach export_log.txt and test_game_log.txt to bug reports
python\           a small Python the editor uses to build tracks (no installation, no console windows)
scripts\          the track builder's scripts (their source is in the GitHub repository)

To remove the editor, delete this folder. It installs nothing.


Licences
--------
The editor is free software under the GNU GPL version 3 (licenses\LICENSE.txt). The programs and libraries it
includes keep their own licences (licenses\). Not affiliated with or endorsed by DreamWorks, Activision or
Nintendo; Shrek and the game belong to their owners.
