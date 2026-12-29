# Changelog

Versions follow [semantic versioning](https://semver.org/). Every release supports one game version: the PAL
GameCube release, game id G4IP52.

## 1.5.3 – 2026-12-30

Game (`ShrekSnC_Patcher`, `Update.cmd`):

- **Performance:**
  - The game needs less processor time everywhere, most of all in split screen with four players, on Farmland, and on
    PCs with 2 cores.
  - The graphics card has less to do: it gets small programs made for each kind of drawing instead of one big one.
  - Waiting for the graphics card no longer keeps a processor core busy.
  - Shorter delay between pressing a button and seeing it: at 60 FPS about 26 ms instead of 74 ms, measured inside the
    port (the screen and the controller add their own).
- **Added:**
  - Options > Video > Framerate Limit replaces Refresh Rate: 30 to 480 FPS, or Unlimited (up to 1000). A PC that can't
    reach the limit now shows fewer pictures and the game keeps its speed, instead of going into slow motion. Online
    games use at most 240.
  - The patcher and `Update.cmd` prepare the graphics as their last step. When that is still needed at a start (a new
    graphics driver or card), the game shows a bar instead of a frozen picture.
  - The version number is shown in the main menu, the window title, `port_log.txt` and `VERSION.txt`, and by
    `Patch.cmd` and `Update.cmd`.
  - Remap Controls shows a "!" when Gas and Stick Up use the same key. The arrows on the port's own menu pages can be
    clicked.
  - `port_log.txt` names the graphics card and its driver.
- **Changed:**
  - Character select: Up and Down no longer jump between the character and the profile. Select goes on and Back goes
    back.
- **Fixed:**
  - Above 60 FPS: water slowed the karts too much, steering answered quicker, and bots changed their minds quicker than
    at 60. At 30 FPS it was the other way round.
  - Above 60 FPS: bots on custom tracks with splits or loops were respawned on the spot over and over.
  - Above 60 FPS: split screen with four players ran in slow motion.
  - Above 60 FPS online: item hits, rockets, respawns and boosts were timed too short.
  - Slow motion for a moment when the framerate changed suddenly.
  - Fast moving objects on custom tracks didn't push and launch karts the way they do in the track editor's Test.
  - Moving the mouse over the port's own menu pages made the game stutter.
  - Return on the Remap Controls page closed the pause menu.
  - Hats stayed behind on the screen or in the wrong place on the results screen and in the row of places.
  - Widescreen: the place and icon on the results screen were apart from the rest of their row.
- **Online:** everyone needs 1.5.3 (1.5.2 games can't join 1.5.3 games).

Track editor (`ShrekSnC_Track_Editor`, still work in progress):

- **Fixed:**
  - The arrow keys now also move road points, rooms, racing line and split points, respawn and patrol points, ground
    shapes, areas and painted paths. Holding a key keeps moving them.

## 1.5.2 – 2026-12-27

Game (`ShrekSnC_Patcher`, `Update.cmd`):

- **Added:**
  - Custom tracks can have their own camera flight before the countdown, and objects that are not drawn but still
    collide and work (both made with the track editor).
  - Options > Controls > Remap Controls, controller mode: Trigger Press and Trigger Release set how far a trigger is
    pulled before it counts as pressed, and how far back before it counts as let go. A bar shows the pull live.
- **Changed:**
  - Remap Controls opens on the device it was opened with: keyboard or controller.
- **Fixed:**
  - Letting go of a controller's trigger could count as a second press, for example the boost sound of the pixie dust
    playing again. It happened most on PCs where Windows adds a second copy of the controller.
  - A hurt voice line played about two seconds late, after a spin-out had ended.
  - Online: the race could stay on the loading screen or a frozen picture forever on a player's PC. It ran out of the
    game's memory on heavier tracks. This looked like it came from picking hats.
  - Online: a player who joined could throw two items with one press, most often when tapping the button quickly. One
    press now makes one item.
  - Online: players who joined couldn't pick a hat when the host was ready first.
  - Online: a player who joined saw their own attacks and item throws start late, depending on the ping. They now start
    at the press.
  - Online: battle mode opened the game's "quit the race?" question instead of the pause menu, and used the menu
    controls during the battle.
  - Online: a player's game could stop getting the other racers' updates after going back to the menus, or in a very
    long session.
- **Online:** everyone needs 1.5.2 (1.5.1 games can't join 1.5.2 games).

Track editor (`ShrekSnC_Track_Editor`, still work in progress):

- **Added:**
  - Look > Start camera: make the camera flight before the countdown from your own views, with a preview in the 3D view.
    Or let the editor do it, or have none. "Show it in Test" plays it in the Test race.
  - "Visible" box on objects: without the tick the object is not drawn in the race, but still collides and works.
  - Moving objects can have changed or own textures.
  - Moving objects can be rotated without key frames. The game's gate, trapdoor and drawbridge turn any way too, upside
    down included, with the rotation rings and the Rotation fields.
  - The track's name can be changed in Look > Sky and music too.
- **Changed:**
  - Checkpoints that a split goes round now count for racers on that split, so their lap counts.
- **Fixed:**
  - Bots didn't take a split that goes round more than half the lap, even at 100 %.
  - Painted ground could have collision that didn't match what is drawn.
  - The camera flight before the race showed the wrong place on custom tracks. It now starts at the track's start line.

## 1.5.1 – 2026-12-25

1.5.0 was never released as a download: this is everything since 1.4.0.

Game (`ShrekSnC_Patcher`):

- **Added:**
  - Update.cmd in the game folder: updates the game from this page without the disc image. It downloads about 7 MB and
    compiles only the game code that changed, so most updates take seconds. Settings, saves and mods stay, and
    `Update.cmd --undo` goes back to the version before. It goes online only when you start it.
  - Processors without AVX2 are supported (AVX is enough: Intel and AMD from 2011 onwards). The patcher picks the right
    version for the PC; PCs with AVX2 get the same fast version as before. Both versions can play online together.
  - Split screen: every player picks their input device on the character select. The device that chose 2 / 3 / 4 Player is
    player 1; the others press Start or A (Enter or Space on the keyboard) to join, and B or Back leaves again. Only
    player 1 can go back out of the screen.
  - Split screen: Remap Controls has a Player row, so each of the four players has their own keys and buttons.
  - Split screen: each player picks their own hat.
  - Custom cups made with the track editor show up after the game's own cups.
  - Moving objects on custom tracks can launch the karts they hit.
- **Changed:**
  - Character select: press A on a character, choose the hat, then press A again (B goes back). Hats are no longer
    changed with Up / Down while browsing the characters.
  - The game folder takes more space (about 1.3 GB, 1.5 GB after an update): it keeps what Update.cmd needs.
  - Making the game again into the same folder only compiles what changed.
- **Fixed:**
  - The race timer could jump to something like 277:47:09 until the next lap (since 1.4.0).
  - Split screen in widescreen: race displays and hats on the position icons were in the wrong places.
  - Split screen: a controller could also move the keyboard player (Steam's desktop layout turns it into key presses),
    and a controller that Windows lists twice could join as a second player.
  - The Music volume had no effect on Dragon's Castle and Dragon's Lair (a bug of the original game).
  - The track titles of Dragon's Castle and Dragon's Lair were messed up in widescreen.
  - Moving parts of custom tracks: their collision lagged behind fast movement.
- **Online:** everyone needs 1.5.1 (1.4.0 games can't join 1.5.1 games).
- **Coming from 1.4.0 or older:** Update.cmd is new, so make the game once more with this patcher. From then on
  Update.cmd does it. Patch into the old game folder to keep your settings and saves.

Track editor (`ShrekSnC_Track_Editor`, still work in progress):

- **Added:**
  - File > Cups: make your own cup from three tracks, with a name and a picture for each track.
  - Custom moving objects: tick "Change to a moving object" on a game model or your own model. Keys for moving and turning, presets (Spin,
    Slide, Up and down, Swing, Roll forward, Back and forth), once / back and forth / round and round, from the race
    start or set off by a lever, timer or breakable. With a preview in the 3D view, and a Mirror button that turns the
    movement round.
  - "Bounce multiplier" slider on every moving part: how hard it launches the karts it hits.
  - Select menu: choose which kinds of things clicks pick.
- **Changed:**
  - The top bar is now Ground, Add/Place, AI and Look. Add/Place holds game models, hazards, roads, triggers and walls,
    with a Back button. Clicking something opens its category (not in Ground).
  - Ctrl+click group select works from every category except Ground. Alt continues an invisible wall (it was Ctrl).
  - "Repeat it" is now called "Repeat to direction".
  - The podium after a cup no longer has a stone pad on the track. Without solid ground at its place it stands at the
    finish line.
- **Fixed:**
  - Repeated copies of a moving object now move in the preview and are set off together with it in the game.
  - Invisible walls got extra collision behind them, which could stick out of thin walls and small rings.

## 1.4.0 – 2026-12-12

Game (`ShrekSnC_Patcher`):

- **Added:**
  - Bots on custom tracks take the racing line's splits by the odds set in the editor (one pick per split and lap).
  - Bots on custom tracks drive through loops: inside a loop the game gives them full gas and keeps them on the
    loop's road (most bots got stuck or fell off before).
  - The racing line's Looseness band works again: bots drift from side to side inside it, as set in the editor.
  - On custom tracks with splits or loops, a bot that stays wedged against something with the gas down is respawned.
- **Fixed:**
  - Above 60 Hz bots could respawn over and over (for example after the finish line).
  - Above 60 Hz the Chicken Bomb, Frog Balloon and Dwarf Tossa moved choppily.
  - Above 60 Hz a dropped pumpkin bomb's sound played at odd times.
  - Voice lines (for example Shrek's boost line) stayed where they started instead of following the racer.
- **Online:** everyone needs 1.4.0 (1.3.x games can't join 1.4.0 games). Make your game again with the new patcher;
  `memcard_a.raw` and `settings.txt` can be copied from the old game folder.

Track editor (`ShrekSnC_Track_Editor`, still work in progress):

- **Added:**
  - Walls tool: invisible walls placed and shaped by hand. Place a wall with one click, then drag its corners, its
    top, bottom and sides; move it with its arrows, sphere and turn ring (or the arrow keys). Each corner can have its
    own top and bottom height. Add corners (switch or right-click), Extend the wall from its first or last corner,
    Loop, Split walls, Mirror (end to end / side to side), wall groups (Shift+click), copy and paste, and Top /
    Bottom collision so a wall's top can be driven on. Walls are drawn see-through (View > Invisible walls).
  - Collision > Edit faces: click a collision face to switch it off, Shift+click to put it back.
  - Ground tool "Edges" mode: walls, fences or rocks along the sides of placed ground, each side with its own style
    and height.
  - Cut corners brush: cut or square the ground's corners by hand (also on ground shapes).
  - Ground shapes have move arrows, a move sphere and rotation rings, and can be tipped and turned over (past 60
    degrees they become a piece of their own). Drawn areas wait for Apply (Enter) and can be moved and turned first.
  - Texture tint, and "Colour only" paint: a see-through colour layer over the painted ground.
  - Soft edges between textures can be painted per texture ("Soft edges between textures").
  - Magnifier buttons in the object lists, and a Hazards list at the bottom: the camera goes to the object.
  - Repeat it: "Rise" makes the row climb or dip.
  - Patrol paths: click the path's line to add a point there.
  - A bottom size handle on shapes and other resizable objects.
  - Arrow key step setting in the Snap menu (default 0.02, Shift = ten steps). Position fields show two decimals.
  - Hold Alt while dragging anything to move it five times slower.
  - Sliders: right-click puts one back to its default, double-click types a number.
  - Saving is safe: a save that fails says so and keeps your changes; the editor asks before saving over a track
    that another editor changed, and before closing with changes not saved. The title shows when the track was saved.
- **Changed:**
  - Arrow keys move an object along its own move arrows.
  - New ground placed beside other ground takes the height of the ground next to it.
  - Ctrl+D is gone (it clashed with Ctrl+W/A/S/D moving the camera slowly); copy with Ctrl+C / Ctrl+V or Duplicate.
  - Steep ground takes its texture from the side, so a wall of ground is no longer one stretched strip.
  - Test no longer writes its copy of the track over your track file.
- **Fixed:**
  - Invisible walls stood at the wrong height in the game (under raised roads, or a little low on roads); they now
    stand where the editor draws them.
  - The loop (and other whole stock pieces) had thin walls under its road and in its rails that could hold a kart in
    place.
  - Houses stood about 2 lower in the game than in the editor.
  - Respawn points inside a loop are left out (racers respawned there could get stuck).
  - Ground brushes no longer land on ground far behind what the mouse is over.
  - Ground under the road's edge can be raised, lowered and flattened.
  - Themed pieces no longer flicker where two faces met.
  - Stitch outlines are only drawn over ground that is shown.

## 1.3.1 – 2026-12-10

Track editor hot fix (`ShrekSnC_Track_Editor` only; the 1.3.0 patcher and games stay as they are, and online
works with 1.3.0):

- **Fixed:**
  - Item boxes, potions, item rows, knights, trolls and the giant frog could only be picked by clicking right on
    their middle (a box select worked).
  - Linked objects (and Ctrl-picked groups) moved apart when dragged by the picked one's middle dot; the dot and the
    arrows now move them all together. The orange group dot is gone.

## 1.3.0 – 2026-12-10

Game (`ShrekSnC_Patcher`):

- **Fixed:**
  - Turned and custom-shaped respawn zones respawn only inside their outline.
  - The Swamp loop (and other whole stock pieces) are solid from the outside too.
  - The giant frog's Size works in the game (it stayed its stock size), and its eyes and its tongue's hit box grow
    and shrink with it (they stayed stock size). Creatures' bones follow their Size, so a troll's weapon hit box
    grows with it too.
- Test tracks: the game skips rebuilding a test track's pack when it came out the same, and builds it more than
  twice as fast when it did not; the 3-2-1 countdown can be skipped (the editor's Test).
- **Online:** everyone needs 1.3.0 (1.2.0 games can't join 1.3.0 games). Make your game again with the new patcher;
  `memcard_a.raw` and `settings.txt` can be copied from the old game folder.

Track editor (`ShrekSnC_Track_Editor`, still work in progress):

- **Added:**
  - Gates, trapdoors, drawbridges and levers can use other textures (Textures list).
  - The giant frog has a Size setting.
  - Water and lava: "Dig the ground under it" option.
  - Water, lava and respawn zones can have a custom shape, drawn and edited like a pit's.
  - Water and lava show their texture in the editor, with a "Preview flow" switch to see it move.
  - Width / length / chain for swapped textures on gates, trapdoors, drawbridges, levers, breakables and scenery.
  - Gates, trapdoors, drawbridges and levers show their game model in the editor.
  - The rotation rings turn with the object, and grouped objects turn together.
- **Changed:**
  - Water and lava no longer change the ground unless "Dig the ground under it" is on. When it is, the ground no longer dips
    around their edge.
  - Ramps, kickers, bumps and table-tops no longer stretch down to a road far below them.
  - Loops can be raised off the ground.
  - Boost pads no longer have the "Works from any direction" option (they always work from any direction).
  - Ground under a road is no longer hidden (it was in the way when making ground under roads and when stitching).
  - Selection boxes turn with the object.
- **Fixed:**
  - Exported tracks no longer contain collision triangles with no area. Driving over one could break a kart's
    position and respawn it.
  - Ground under a bridge or overpass can be raised and lowered.
  - Loops and ramps with their own textures, and themed ramps, are easier to click: their drawn shape is picked,
    not a box round it.
  - Split points follow the racing line when it is moved.
  - Gates, trapdoors and drawbridges can be clicked on their model.
  - A point added between two road points no longer moves the road.
  - Checkpoint and finish trigger boxes stay visible with "Road outlines" off.
  - Ground that a terrain shape brings can be removed, stitched and unstitched like placed ground.
  - Ground brushes can be made much smaller (down to 0.25), to move single ground points.
  - Water and lava zones keep their own flow speed, in the editor's preview and in the game, even when they share a texture.
  - The Ground tool's Area rectangle lies square to the camera.
  - Ctrl+drag starts a selection box even when an object is under the mouse.
  - Undo and redo keep the picked object.
  - Basic shapes have handles on their sides and top: drag them to change the width, length and height.
  - Hold Ctrl while dragging a slider to move it slower.
  - The move arrows turn with the object.
  - Particle effects (Triggers tool > Effects): 48 of the game's own effects - fire, steam, smoke, mud geysers, water spray,
    sparkles, fireworks and more. They start when the race loads, only by rule cards, or again every few seconds,
    and can be turned, tipped or turned over to aim them.
  - Faster Test: with nothing changed (also after restarting the editor, or after only moving the camera or picking
    another test character) it goes straight into the game; the export itself is about 40% faster; and when the
    track comes out the same, the game skips rebuilding its pack (track-only packs also build it twice as fast).
  - Test starts sooner still: the editor builds the test in the background a second after your last change, so
    pressing Test usually opens the game at once; the 3-2-1 countdown is skipped; and the game builds a test track's
    pack more than twice as fast. Right-click the Test button to turn "Build ahead while editing" or "Skip the
    countdown" off.
  - Particle effects that use a track's own texture (fire, torch flames, lava blobs, mud geysers, gold sparkles,
    fireworks) now show: their textures are copied into the track.
  - Changing a particle effect keeps its other settings.
  - Moving and turning pits, zones and triggers is smooth (the roads are no longer rebuilt while dragging).
  - Pits and zones have the same Rotation field as objects (turn steps, Q / E, Turn 90).
  - The blue selection box fits tipped and turned-over objects.
  - Size handles get smaller when the object is far away, and never cover its "+" move dot.
  - Dragging a Rotation value no longer jumps to an old value.
  - Position and Rotation fields have small arrows to step a value (hold for more; Shift: a tenth).
  - The arrow keys move the picked object (or group, pit, zone) 0.1 along the ground as seen from the camera; Shift: 1.
  - The texture picker is a window of its own: move it, make it bigger, and set the texture size; nothing is cut off.
  - Whole game-model pieces and themed ramps, kickers, bumps, table-tops, bridges, shacks and houses can be tipped and
    turned over (rotate rings and the three Rotation values), in the game too.
  - Ramps, kickers, houses, bridges, text signs and pictures have resize handles; other objects with a Size grow and
    shrink in proportion from theirs. Hold Shift on a game model's handle to stretch it one way only (in the game too).
  - "Repeat it" for any object: copies in a row (fences, walls ...), shown as you change them. Drag a side handle to add
    or take away copies that way; set the count, the way and the gap in the panel.
  - Textures can be moved and turned (Move / Turn under each texture size): roads, edges, walls, ground textures,
    paths, shapes, pits, spin patches, zones and swapped game-model textures.
  - "Pick a face in the view": click one face of a shape to give it a texture of its own, or a part of a game model or
    themed piece to jump to its texture.
  - Shapes have "Whole shape" and "One face" buttons above their texture. In One face, click faces of the shape: each
    one's texture, texture size and Move / Turn are its own, so turning one face's texture leaves the others alone.
  - The arrow keys move the picked object along one axis at a time (the one nearest the way you press).
  - Changing the size of a tipped or turned-over shape no longer moves it up; it grows from its base, and its arrows sit
    at its drawn box.
  - "Split the road here" on a road point: the road ends there with no ramp, and the points after it become a road of their own (a loop opens there).
  - Respawn zones that are not seen show their top and bottom in the editor.
  - The giant frog no longer shows a second model inside it in the editor.
  - The giant frog is drawn at its real in-game size (it was 2.5 times too big in the editor).
  - Clicking above a turned or tipped object no longer picks it: picking uses its drawn faces. Objects stay pickable
    when the camera is very close to them.
  - Click anywhere inside a hazard or zone to pick it (the smallest one when they overlap; a hazard inside another can
    be picked).
  - The move arrows keep the same size on screen at any distance.
  - Groups show the picked object's move arrows and rotate rings: they move and turn together. "Link them" in the
    group panel links objects into one piece: a click on any of them picks them all.
  - A tipped shape's size handles are all there (its middle dot sits at its middle), and holding Shift on a game
    model's handle stretches it one way again.
  - Plain ramps, kickers, table-tops and bumps have "Whole piece" and "One face": their top, each side and their end
    can have a texture, size and Move / Turn of their own. Their side textures are no longer slanted.
  - "Copy its look" / "Paste the look" carry one face's texture, size and Move / Turn to another face.
  - The picked face is outlined only (no yellow fill).
  - "Repeat it" has a Curve (each copy turned more than the one before: fences round a bend) and a Start shift (across
    and up) to line copies up.
  - Zones: "What it does" is now "Effect", with a "Nothing" choice (only its look); "Draw the shape" is now "Draw".
  - Ctrl+V with the mouse on nothing pastes in front of the camera, not far away.
  - Building ahead while editing is off by default (right-click Test to turn it on).
  - The side panels' edges no longer draw over pop-ups and pickers.
  - Zones and hazards: in the Hazards tool a click inside one picks it, not an object over or under it; from the object
    tools, a click on one where no object is picks it. The picked one has x / y / z move arrows and a turn ring, and a
    click on its middle dot no longer moves it (it moves once dragged). Only its middle dot drags it around; a click
    elsewhere inside it just picks it.
  - Hold Alt (as well as Ctrl) while dragging a slider to move it slower.
  - The Game models list shows each model as the 3D view draws it, with its textures (they were flat-coloured
    triangles). The pictures are drawn a few at a time as the list shows them and kept in the cache's thumbs_gl folder.
  - "Automatic item rows" (the item boxes the game build adds along the race route, not shown in the editor) moved
    from the Game models list to the Hazards tool, under Laps, and is now off by default, also for older tracks.
  - A new object (placed or pasted) is the picked one, also on tracks with repeated objects (the one picked before
    stayed picked).
  - Texture and surface settings renamed: "Texture", "Full model" / "Pick face", "Texture size", "Reset faces",
    "Color tint", "Surface" (each surface with its top speed in %; "Stone" is the default).
  - Zones' and hazards' middle dots show in the Game models and Triggers tools too; clicking one picks it there (even
    over an object) and opens the Hazards tool on it.
  - The "?" button in the top bar lists every key and mouse control (camera, picking and moving, editing, ground
    brushes, drawing outlines).
  - Roads passing near and above another road no longer get a grey wall down from their edge (the deck under raised
    parts is gone, in the game too).
- **Removed:**
  - "Copies along the road" (Repeat it with its Curve does rows now).

## 1.2.0 – 2026-12-09

Game (`ShrekSnC_Patcher`):

- **Fixed:** a freeze in custom tracks when a racer respawned on top of another kart. Respawns now pick a free spot,
  and a racer whose position breaks is respawned instead of hanging the game.
- **Computer racers on custom tracks:**
  - They take racing-line splits as often as the track says.
  - They drive more loosely where the track asks for it.
  - They get round loops (the game's own loop pieces too).
  - They no longer get stuck on drawbridges.
  - When stuck while still moving, they plan their way again instead of respawning.
- **Added:** custom tracks can have their own surfaces (any top speed and grip).
- **Online:** everyone needs 1.2.0 (1.1.0 games can't join 1.2.0 games). Make your game again with the new patcher;
  `memcard_a.raw` and `settings.txt` can be copied from the old game folder.

Track editor (`ShrekSnC_Track_Editor`, still work in progress):

- **Added:**
  - Racing line:
    - Splits, with how often computer racers take each one, and an arrow showing their direction.
    - A Looseness slider: a band shows how far from the line the computer racers may drive.
    - Ctrl+click or Ctrl+drag a box to pick several racing-line and split points and change them together.
    - Points can sit on objects (loops, ramps, shapes); split points have move arrows.
  - Ground:
    - Grid size per area (5, 10 or 20).
    - Scenery, Texture and Surface brushes.
    - Custom surfaces (speed 0–200 %, grip 0–100 %).
  - Texture width and length (linked or separate) on roads, pits, zones, paths, shapes and the ground.
  - Hazards panel with copy / paste; zones and pits redone (round, square or custom pits with walls, bottom and fog).
  - Boost and launch pads can tip up or down, and show an arrow for their direction.
  - Road tool: click a road's centre line to add a point there.
  - The camera position is saved with the track.
- **Changed:**
  - Splits are drawn as the computer racers drive them.
  - Ground can now be raised past a road's open end under a bridge.
  - Respawn points inside lava are left out of the track.
  - The racing line follows drawbridges.
- **Removed:**
  - The Ground grid drop-down (replaced by Grid size).
  - The racing line's "Pen: click to add points" switch: clicking the line adds a point, and "New line (Pen)" stays.
  - "Fork" is now called "Split".

## 1.1.0 – 2026-12-08

- **One game download**: `ShrekSnC_Patcher` now makes the one game build with everything – single player, split
  screen (Multiplayer > Local) and online play (Multiplayer > Host / Join). The separate online patcher is gone.
  The game folder is called `Shrek SnC PC` and has a `mods` folder for tracks and characters.
- New download: `ShrekSnC_Track_Editor` – the track editor, **work in progress (beta)**. Roads, ramps, loops and
  bridges, ground painting and terrain, scenery and buildings from the game, hazards, moving parts and levers, the
  AI's racing line, respawn points, sky, fog and music, and a one-click test drive in the game. It carries no game
  files and reads them from your patched game folder.
- Custom tracks can have their own respawn points and respawn surfaces.
- Fast Loading now also runs unlimited while a race level loads.
- Online: every player needs 1.1.0 (games made with 1.0.0 can't join 1.1.0 games). Make your game again with the
  new patcher; your save (`memcard_a.raw`) and `settings.txt` can be copied over from the old game folder.

## 1.0.0 – 2026-12-06

First public release.

- `ShrekSnC_Patcher`: makes the PC port from your own PAL disc image (offline play, split screen)
- `ShrekSnC_Online_Patcher`: the same with online play (LAN and internet, up to 4 players; host lobby, shared
  character select, staying together between races)
- Video options in the game's own menu: refresh rate (high refresh rates supported), widescreen, resolution scale,
  texture filtering, borderless fullscreen, FPS counter
- Keyboard and controller remapping in Options and in the pause menu
- Fast forward (hold Tab), savestates (F5), fast loading
- Drop-in `mods` folder for tracks and characters (packs are built from your own game files at start)
- Race AI follows loops, gates and new routes in custom tracks
