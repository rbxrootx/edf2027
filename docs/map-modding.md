# Map Lab and mod staging

## City Studio 3D

Install Panda3D with `python -m pip install panda3d`. Open **City Studio 3D** in Map Lab
and choose an extracted xMap with its companion xRes, or launch directly with
`python tools/map_editor.py --city path/to/project.json`. A project needs a valid
map source. The first load decompresses the model archive in the background.

Use WASD to pan, right drag to orbit, the wheel to zoom and F to center the selection.
Drag a mesh to move it across the ground plane. **Snap 10** in Map Lab applies here.
Q/E turn by 15 degrees, Page Up/Down change height, Ctrl+D duplicates and Delete
removes supported instances. Use Ctrl+Z/Y to undo and redo. Ctrl+S saves the project.
Choose **Build mod** in Map Lab to package the changes and preview in EDF2027.

The viewport uses source DXM triangles, available diffuse DDS textures, a reference
ground plane and editor lighting. It does not simulate the game shaders, damaged
buildings, texture overrides or mission logic. Use the game to verify the final render.

## In-game 3D placement

Start a mission and press **F3**. The small Map Lab panel sits over the city's
actual game-rendered geometry, materials, shaders, and lighting. Choose a disc
object, set the forward distance, side offset and turn angle, and press **Place in 3D view**. The game projects that
distance along the camera heading, finds the ground there, and places the object.
Press F3 again to move through the mission, then reopen it for another placement.
The panel shows the result of each placement. Scroll to reach the placement
controls on small displays. **Reset placement** restores the default distance
and clears the offsets. The console equivalent is `placeview tank 25 90 -6`.
This places a tank 25 metres ahead and 6 metres left, turned 90 degrees.
In online play the host places shared tanks. The other props are local.

For a practice range choose **Map Lab → Proving Ground** and deploy into
**Arrival**. The campaign still runs. Press F3 for extra waves, a practice
enemy cleanup command and building destruction. The host runs those controls.
The bike, helicopter, position reset and weapon refill are solo options.

Successful placements are appended as `place` commands to
`map-lab-placements.cfg` in EDF2027's user data folder. In the desktop Map Lab,
press **Import 3D** beside the script editor and select that file, then save and
build the project. Imported objects become scenario placements when the mod is
run. This first 3D workflow places `rock`, `tank`, `soldier`, `helicopter`, and
`bike`; existing `.xMap` geometry is still edited in the desktop Map Lab and
requires a game restart to preview. The F3 panel does not yet select or drag
existing map geometry.

`Map Lab` edits **scenario placements** and existing `.xMap` object positions.
It saves a JSON project and compiles spawn waves to EDF2027's existing console
script format. The canvas uses game X/Z coordinates; Y, count, type, delay, and wave spacing
are editable in the inspector. Drag a marker to move it, use the wheel to zoom,
hold the middle mouse button to pan, use **Snap 10** for a ten-unit grid,
and use **Fit** to frame your placements. **Undo** and **Redo** restore layout
edits; the script text field has its own text undo. The script panel accepts
extra EDF2027 console commands. The editor uses only Python's standard library.
Select a wave to preview its fixed-position formation: the dashed circle shows
its outer radius, and up to 80 enemies appear as small dots. The preview uses
a zero heading; the game rotates the ring toward player 1's camera heading at
spawn time. **Wave spacing** defaults to five world units and accepts 0.5–100.
Use **Preview** above the script field to inspect the compiled commands before
exporting them.
Use **Commands** to search the game's mission, timing, wave, player, and debug
commands and insert an editable example at the script cursor. Position and wave
examples use the inspector's X/Y/Z, type, and count fields. The palette shows
each command's syntax and purpose; the full command reference is in
[console.md](console.md).
Use **Check** to find malformed wave, placement, mission guard, timing, player,
and common debug commands in the extra script. Double-click an issue to jump
to its source line. Unknown and custom console commands are validated by the
game when they run.
**Wave timeline** shows the scenario placement list by time. Drag a wave marker
to retime it, choose a 60- to 3600-second range, and change the time zoom or
one-second snap. The compiler reorders timed waves by their new delays; Map Lab
Undo and Redo restore timing changes. Use **Refresh** after editing the same
wave in the main inspector. Freeform script commands stay in the text field.
For a wave that should start after the current fight, select it and enable
**Wait for invaders before wave**. Set the maximum number of live invaders and
an optional timeout (0 waits indefinitely). Map Lab inserts `waitclear` before
that wave's `spawn` command. The time marker is the earliest start; clearing
enemies can move this and subsequent waves later. The game counts all live
invaders in the mission, including retail enemies.
For a wave tied to a place instead of a timer, select it and enable **Trigger
this wave near player**, then set **Area radius**. Map Lab arms these waves as
independent `whennear` events immediately after the mission guard, before any
timed waves begin. Their canvas dots and circles move together. They appear as
**Zone** in the placements list and **Area** in the timeline; timeline dragging
is disabled because they have no start time. Either live player can trigger a
zone in Cooperative Play. A zone wave cannot also use a delay or `waitclear`.
An automated Map Lab project reached Mission 1 with a structured zone and a
five-second timed wave. The zone created three ants at tick 5231; the timed
wave created one spider at tick 5531, both with zero spawn failures. See
`out/native-bridge-run/binding-validation-20261227-103618-c65ae1cf/game.log`.
In a rebuilt Mission 1 run, a script spawned two ants, held at `waitclear 0`,
and resumed only after the live invader list was emptied at tick 5854. The
local diagnostic log is
`out/native-bridge-run/binding-validation-20261227-082004-5d39ff53/game.log`.
For location-triggered events, enter X and Z in the inspector and choose
**Insert zone**. It adds `waitnear X Z radius` at the script cursor; put a
`spawn` or other console command on the following line. The canvas previews
these areas as green circles. The script continues when any live player enters the
area. Script lines run in order, after the timed placements. The
[console reference](console.md) lists the commands.
**Area wave** inserts both a `waitnear` trigger and a fixed-coordinate `spawn`
line using the type, count, and X/Y/Z fields in the inspector. Choose a radius
in the dialog. The wave runs when any live player enters the circle.
**Insert script area wave** inserts a one-line `whennear` event in the freeform
script field. It lets later
script lines run while that circle waits for any live player, so several locations can
arm waves at the same time. The canvas draws these one-shot zones in orange.
Map Lab can drag their center dots and checks the nested `spawn` arguments.
In an automated Mission 1 run, two events armed at tick 5231, both fired on
that tick, and one created three ants with zero failures. A later scripted
wait completed at tick 5351. The log is
`out/native-bridge-run/binding-validation-20261227-102638-28c41d74/game.log`.
On the scenario canvas, drag the center dot of a `waitnear` circle to move its
X/Z coordinates. Map Lab updates that script line while keeping its radius and
timeout. The script text field's undo restores a drag. **Snap 10** applies to
these script markers too. Each marker shows its source line number.
Use **Place object** to insert `place <asset> X Y Z yaw` at the script cursor.
The scenario canvas previews these placements as squares. The available disc
assets are `rock`, `tank`, `soldier`, `helicopter`, and `bike`. The game creates
them when the script runs; they do not modify the original map object table.
Drag a placed object's square on the scenario canvas to change its X/Z
coordinates in the script; its height and yaw stay as written. Fixed-position
`spawn` lines appear as orange triangles; drag one to change its X/Z while
keeping count and height. The square and triangle handles are connected to
their true positions by short lines so they remain separate from a trigger at
the same point. The canvas can move standalone `waitnear`, `whennear`, `place`, and
fixed-position `spawn` lines. Edit combined command lines and other console
commands directly in the script field.
The location trigger reached its "player entered area" branch in a rebuilt
Mission 1 run (`out/native-bridge-run/binding-validation-20261227-014443-7889e663/game.log`).
An Area wave script generated through Map Lab was also run in rebuilt Mission 1:
after `waitnear 340 -150 100000`, the game created two ants at fixed coordinates
`340 0 -150` and logged `area-wave-runtime-complete`. The run reached rendered
city gameplay; see
`out/native-bridge-run/binding-validation-20261227-061113-f9f25558/game.log`.
The large trigger radius made this a command-path check; a smaller play area
still needs a movement-based playtest.

For a ready-made Map01 city mission with timed enemy waves, see
[City Ambush](city-demo.md). The extracted game also contains original
[developer debug scripts](retail-debug-assets.md), viewable from **Game files**.

```powershell
python tools/map_editor.py
python tools/map_mod.py export my-scenario.json my-scenario.cfg
python tools/map_mod.py build my-scenario.json mods/my-scenario my-scenario
```

Open the in-game console with the backtick key while the intended mission is
running, then enter `exec C:/path/to/my-scenario.cfg`. The generated script
waits for a player before spawning. See [console.md](console.md) for commands.

The mission field is a retail mission folder id such as `M202` for Mission 1.
Map Lab scripts include `requiremission M202`: they stop without spawning if
another mission is running. The game reads the id from the mission files it
loads. Placements still need coordinates from the target mission.
Choose **Game files** to point Map Lab at the extracted disc. Its inventory
shows each mission's map name read from `Mission.bvm`. Set **Mission**, then
choose **Mission map** to open the matching `.xMap` directly. On the local
retail extraction, 72 of 73 mission scripts name exactly one map (M202 names
Map01); M999 names none and needs manual selection. You can switch sources
while the project has no map or texture edits. Once it has those edits, Map Lab
keeps them tied to the original map file.

## Edit map objects

Choose **Open .xMap** and select a map from an extracted game folder. Switch to
**Map objects** mode. The editor reads the companion `.xRes` beside the map in
the background and draws the placed models as colored, rotated footprints.
Low ground pieces, props, and taller buildings use different colors. Each
footprint is a compact convex outline derived from the model's vertex positions.
It helps select irregular models and judge their placement, but does not show
holes, textures, or the exact rendered silhouette. Use **Model footprints** to
toggle the view. The first load may take a while; later loads reuse a small
geometry and texture metadata cache under
`%LOCALAPPDATA%\EDF2027\map-cache`. No game meshes or texture pixels are stored in
that cache. Without the companion `.xRes`, the editor still shows instance dots.
Selecting a dot or footprint shows its `.Dxm` model name. Choose a name in
**Model** to highlight matching objects, and use **Find next** to cycle through
them. **Object browser** lists object indices, model names, current positions,
yaw, edit state, the raw `extra` field, and recognized `SSC` collision entry
counts. A value such as `1 + 1` means the model contains two recognized
collision payloads, each with one header entry. These counts do not describe
triangle geometry or guarantee a collision hit at every point.
Search by model, index, or `extra` value; **Linked metadata only** narrows the
list to records whose `extra` field
is not `0xffffffff`. Double-click a result or choose **Go to object** to center
it on the map. The browser shows up to 500 matching rows at once; refine the
search to see later matches. The meaning of nonempty `extra` values is still
unverified, so cloning and removal remain guarded for those records. The
selected object's status line also shows its `SSC` counts. The reader was
checked against the seven local retail `.xMap` files; missing payloads appear
as `—` in the browser.
With **Show selected SSC bounds** enabled, selecting a map object outlines the root bounds
of its collision tree entries in the top-down view. The first `SSC` payload is
cyan; further payloads are dashed purple. The bounds follow the object's
position and yaw, including edits and clones. They are broad collision
envelopes rather than triangle outlines; being inside one does not prove a
collision hit. The root layout was checked across 1,253 entries in seven local
retail maps, with no header-count mismatches.
**3D collision mesh** opens a read-only isometric view of the selected model's
SSC triangles. Choose a payload group, drag to pan, use the wheel to zoom, and
switch between wireframe and filled triangles. The view applies the object's
position and yaw. It samples at most 3,000 triangles for large models and does
not apply pitch or roll. This is a mesh inspection tool, not collision editing.
The parser traversed 685,314 triangles in the seven retail maps with matching
triangle counts and no invalid vertex pointers. Some stored plane records did
not match their three linked vertices, so the preview uses vertex positions
and leaves plane interpretation for future editing work.
**Scale selected model…** accepts separate X, Y, and Z factors from 0.25 to 4
for every instance of the selected `.Dxm` model, including clones. Enter
`1 1 1` to restore the original. Map Lab previews
the new visual footprint and SSC bounds; project Undo and Redo restore the scale.
**Build mod** writes paired `.xMap` collision and `.xRes` model assets. **Export
map** also writes a matching `.xRes` beside the chosen `.xMap` when a model scale
is queued. It requires an unused companion filename and keeps both extracted
source files intact. The scale changes POSITION vertices, NORMAL and TANGENT
directions, SSC collision vertices, planes, and tree bounds. Older projects
with a single uniform factor still load. It does not edit individual triangles
or model parts.
At 1.5×, all 606 readable SSC model resources across the seven extracted maps
passed the scale writer's same-size checks. All 148 Map01 collision models had
matching `.xRes` models and scaled POSITION streams.
A staged Map01 building stretched X 1.5×, Y 2×, Z 0.75× reached Mission 1
gameplay with both patched archives; `groundprobe` measured Y 47.00 at the
building, versus Y 23.50 before scaling.
Select a dot and drag it, or enter X/Y/Z and rotation in the inspector and
press **Apply**. Enter an index in **Map object #** and choose **Go to** to
center a specific instance. Right-drag a rectangle to select several objects,
then drag any highlighted object to move the group together. **Snap 10** applies
to the group offset. **Duplicate group** copies every selected object 20 units
east, keeps their spacing and rotation, and selects the new block for dragging.
Objects with linked metadata cannot be duplicated; the editor checks the whole
selection before changing the project. **Rotate -90°** and **Rotate +90°** turn
selected objects and their model yaw around the center of the selected layout.
These actions support undo and redo. Edited instances appear orange. **Duplicate** adds a new
instance of the selected model, offset 10 units so it can be dragged into place.
New instances are blue diamonds. **Delete** marks selected original instances
for removal, or restores them if already removed; removed objects appear as red
crosses. It deletes selected duplicates. **Revert moves** resets the position
of selected originals. The project's JSON stores moves, additions, removals,
the SHA-256 of the source map, and its local path.
**3D bounds** opens an isometric neighborhood around the selected object using
each model's cached X/Z extent and height. Change the radius or view angle,
right-drag or middle-drag to pan, and use the mouse wheel to zoom. The camera
tracks the drag in all four view angles, so the object under the cursor follows
the mouse. Click a bound to select its map object, and use **Raise 5**, **Lower 5**, or the
rotation buttons to edit its transform. These edits use the same Undo history.
Use **Refresh** after edits made in the main Map Lab window while this view is open.
The view draws the nearest 260 bounds for responsiveness; it is a placement
preview of model extents, not the game's textured mesh rendering.
With a map object selected, **Add collision probe** inserts a `groundprobe`
command at the script cursor using that object's current X/Z and Y. Run the
script in the game to log the first downward collision hit at that point.
This samples one point of the game's collision world; it is not a complete
collision mesh preview.
**Add 7×7 scan** inserts `groundscan` for the selected object with a radius
based on its model footprint. Run the script in a mission, then choose
**Import scan log…** and open the game's `game.log`. Map Lab shows measured
heights over the map: blue for lower hits, orange for higher hits, and red
for misses. If the log has several complete scans, choose one by number. The preview is
temporary and is cleared when another map or project opens. Its 49 points
do not replace a collision mesh.
To inspect a mod's effect on collision, import its scan first, then choose
**Compare baseline…** and open a log from the original map. Both scans must
use the same center, radius, and base Y. Map Lab picks the last matching scan
from the baseline log. The overlay marks raised cells orange,
lowered cells blue, new hits green, removed hits pink, and unchanged cells gray.
Changes within 0.05 world units count as unchanged.
To place several copies of a model, choose it under **Model**, enable **Stamp
model**, and left-click the map. **Snap 10** also applies to stamped positions.
Each stamp uses a compatible original instance as its template; the status line
shows when the chosen model has linked metadata and cannot be stamped yet.
Disable **Stamp model** to select and drag objects again. Use the inspector to
adjust a stamped object's height and rotation.
For roadsides, rubble, or rows of props, choose a stampable **Model**, enable
**Paint model**, set **Spacing** from 5 to 1000 game units, and left-drag across
the map. Map Lab places clones along the drag path, retaining the template's
height and rotation. **Snap 10** applies to painted positions. A stroke is one
Undo/Redo action and is limited to 500 new objects. Turn off **Paint model** to
select objects again.
Reopening the project attaches that source automatically when it is still
available; otherwise use **Open .xMap** to locate it.

Choose **Export map** and save into `mod/assets/Map01/Map01.xMap` (adjust the
folder and filename for the map you opened). The exporter changes selected
transform fields and, when additions or removals are present, appends a new instance table
with recalculated model-name references. It writes a new SGSL wrapped file.
It cannot overwrite the source. A queued model scale exports the matching
`.xRes` beside the `.xMap` so visible geometry and collision stay paired.
`python tools/xmap.py path/to/Map01.xMap` lists
embedded models and the number of objects for format inspection.

**Build mod** packages the current project into a new mod folder. It exports
the changed map under `assets/`, the scenario under `scripts/mission.cfg`, and
a `mod.json` manifest. The builder writes into a temporary folder beside the
chosen output and publishes the mod only after every asset succeeds; a failed
build leaves no partial mod at the requested path. Place the new folder under
your mods folder to use it
with `tools/mods.py`.

### Replace map textures

After Map Lab loads the companion `.xRes`, choose **Textures…** in the inspector.
Search the texture names and select one. **Preview** shows the original texture
or the selected replacement inside Map Lab. The first original preview decodes
the map archive in the background; later previews reuse it while the browser is
open. Alpha appears over a checkerboard; alpha-only masks appear in grayscale.
For DXT1, DXT3, and DXT5 textures, **Paint** opens a color brush. Choose a
color and radius, drag across the preview, then **Save DDS and use in mod**.
Map01's 8-bit water opacity mask also opens in **Paint**; black clears opacity
and white fills it.
Map Lab updates the DDS mip levels, keeps the source header and byte size, and
queues the saved file as a replacement. Color painting preserves transparency;
painting the water mask changes its opacity. **Undo mark**
removes the most recent brush point before saving. Save to a new filename when
painting an existing replacement so project Undo can restore the older file.
Use **Export original DDS** to get a
template in a new local file. Edit its pixels in a DDS editor while keeping its
header, compression format, dimensions, mip levels, and total byte size. Use
**Use replacement DDS** to add it to the project; an asterisk marks queued
replacements. **Remove replacement** clears one. **Undo** and **Redo** also
restore texture choices. **Build mod** writes a patched `MapXX.xRes` under the
mod's `assets/MapXX/` folder alongside any edited `.xMap` and mission script.
The original `.xRes` remains intact. Building an archive can take a while and
the literal SGSL output is larger than the retail compressed file.

Map Lab can scale existing model and collision geometry along each axis. It does not
yet move individual vertices, create new meshes, or add arbitrary object types.
Use **Menu buttons** beside the scenario script to add up to eight named actions
to the in-game F1 **Map Lab** page. Each action has its own console script and
project Undo/Redo support. **Build mod** writes the scripts and menu entries;
each action starts with a guard for the project's selected mission.

### Edit existing mission route points

Choose **Game files**, set the project mission, then choose **Edit mission
routes**. The route editor opens that mission's `Mission.xPath`. Select a point
from the list or canvas, drag it on the X/Z view, or enter X/Y/Z and choose
**Apply**. Lines show links whose relative pointers resolve to another point;
the list, target selector, and selected canvas label show readable group and
point names from the game's XPTH file. Records without a direct text label
remain numbered. Selecting a point highlights its incoming and outgoing links. Choose an
**Outgoing links** row, select a target point, and choose **Retarget link** to
redirect that existing slot. **Revert link** restores its original target.
The reader ignores slot-like bytes in the name text area, and other link
records are not drawn or changed. **Undo**, **Redo**, and **Revert point** work inside the
route editor; **Use in Map Lab mod** adds its moves to project Undo/Redo.
**Build mod** packages the patched file at
`assets/Mission/M###/Mission.xPath`. **Export .xPath** writes a standalone copy.
The extracted source is never overwritten.

The editor changes only existing point coordinates and validated link slots.
It keeps point count, group order, names, and every other byte of the decoded
file. It cannot yet add or remove points or create link slots. The parser read all 85
local retail `.xPath` files, totaling 2,092 points and 1,594 resolved links.
It reads all 278 group labels and 2,007 direct point labels; the remaining
85 point records use backward references that the editor leaves unnamed.
A Map Lab mod build moved M202 point #1 five units on X, from 127.6566 to
132.6566. Only decoded offsets 180–183 (that point's X float) changed in the
72-point file, and all 70 resolved M202 links stayed the same. A route-only
pack staged this file over the local extraction; the rebuilt game reached a
live M202 player at tick 6016 and completed a ten-second mission script at
tick 6736 before a controlled quit. This confirms the edited route file loads.
Link retargeting also changes only its existing four-byte relative pointer.
Enemy or vehicle path behavior still needs an in-game check.

### Edit retail mission strings and bytecode

Choose **Game files**, select the extracted game folder, and use **Edit mission
BVM script**. The browser opens the selected mission's `Mission.bvm`; you can
also choose another `.bvm` file. Search its decoded string table, select a name,
enter a replacement, and choose **Change selected**. Replacement text must encode
to exactly the same number of CP932 bytes as the original. This preserves every
bytecode and string offset. **Use in Map Lab mod** saves changes for the selected
project mission; **Build mod** then packages them beside its map, texture, and
scenario edits. Project undo and redo includes the queued BVM changes. You can
also choose **Export patched BVM** to write a separate compressed file without
changing the extracted original. Place that export at, for example,
`mod/assets/Mission/M202/Mission.bvm` and stage the mod through the loader.
**Inspect / edit code** lists the constructor and mission instructions with
function labels and branch destinations. **Go to target** follows a selected
main-code branch. Select an instruction with an operand, enter replacement
bytes as hex, and use **Change operand**. The opcode and operand width stay
fixed, so code and jump addresses do not shift. Four-byte `push` instructions
also have a **Float32 push value** field for direct numeric edits. This is for advanced script
edits: changing a numeric value, string offset, call ID, or jump offset can
change mission behavior. The decoder parsed 28,790 main instructions and 113
constructor instructions across the 85 local mission BVMs. Opcode lengths and
names were cross-checked with the
[community EDF mission tools](https://github.com/mp-s/edftools).
For a text listing, run `python tools/bvm.py path/to/Mission.bvm --code all`.
To add code, select a **main** instruction and enter assembly in **Insert
assembly**, then choose **Insert before**. Separate instructions with semicolons,
for example `push_one; pop`. Operands use hex bytes, such as `push 0000803f`
for a four-byte float constant. Local labels can drive branches, for example
`loop: push_one; jmp @loop`. Use `push 42i` for a signed decimal integer or
`push 3.5f` for Float32. The project saves the assembly text with the compiled
bytes, so labels remain visible when it is reopened. A `+` marks an insertion; **Remove insertion**
reverts it. **Use in Map Lab mod** packages the insertion with the project.
Existing relative branches and function entries are relocated to enter an
insertion at their original target, and branches are widened when needed.
Use **Remove original** to delete a main-code instruction; `-` marks it, and
**Restore original** cancels the deletion. A referenced instruction needs an
insertion at the same offset before it can be removed; `R` marks this
replacement. Branch and function addresses are repaired when code shrinks.
Inserted branch operands are signed little-endian displacements from their
opcode in the pre-relocation layout. This is low-level VM code: inspect stack
effects and test the mission after changing control flow. High-level mission
source editing is still open work.
Only use names or resources the game can resolve.
The BVM header and string region follow
the [community BVM format notes](https://github.com/KCreator/Earth-Defence-Force-Documentation/wiki/BVM-format)
and were checked against the 85 local EDF 2017 mission BVM files.
Addition and removal support source objects with `extra == 0xffffffff`; other instances have linked
metadata that has not been decoded. Map object
record fields are inferred from the retail files. The exported file passes
decoder round-trip checks. A Map01 streetlight duplicate was staged with the
rebuilt game, reached Mission 1 gameplay, and exited cleanly after the
`rebased-clone-loaded` marker. The diagnostic log is
`out/native-bridge-run/binding-validation-20261227-020304-5eb814c2/game.log`.
Removing Map01 object 91 with the same rebasing also reached Mission 1 gameplay
and quit normally; see
`out/native-bridge-run/binding-validation-20261227-021254-c64922c7/game.log`.
One collision comparison used a safe `bd_s_1020a.Dxm` building clone at
X 340, Z -150 on Map01. The staged file decoded from 11,471 to 11,472
instances. In rebuilt Mission 1, `groundprobe 340 -150 0` hit Y 1.00 on the
unmodified map and Y 23.50 with the clone. This verifies a collision surface
at that sampled point moves with this model clone. Other models and positions
still need individual checks.
Local logs are
`out/native-bridge-run/binding-validation-20261227-082959-81354259/game.log`
and `out/native-bridge-run/binding-validation-20261227-083203-4f715c43/game.log`.
The rebuilt game also ran `groundscan 340 -150 30 0` in Mission 1 and logged
49 completed hits spanning Y -0.1 to 60.0. Map Lab loaded the extracted Map01
with 11,471 objects and imported those 49 samples from
`out/native-bridge-run/binding-validation-20261227-085314-dceedfbf/game.log`.
For a Map01 `bd_s_1020a.Dxm` object, the desktop mesh view rendered 2,772
triangles in its first SSC payload and 811 in its second.
A 1.5× model-scale prototype enlarged 5,060 `.xRes` POSITION vertices and
scaled the matching SSC collision tree. In rebuilt Mission 1, the same clone's
`groundprobe 340 -150 0` hit Y 35.25 instead of Y 23.50. The game reached
rendered gameplay with both archives patched. The production **Build mod**
output matched those two runtime-tested prototype archives byte for byte.
The scale run is logged at
`out/native-bridge-run/binding-validation-20261227-093250-84af92dc/game.log`.

### Instance table boundary

Map01 contains 11,471 records in the table named by header fields at offsets
`0x10` and `0x14`. The records are 32 bytes each. A test that appended a copy
and repointed the header loaded the file but crashed during the game's map
construction (`__imp__sub_820B4D58`, null guest pointer). Removing object 91
by either swapping in the final record or shifting later records crashed at the
same instruction. Changing only object 91's model reference to object 0's
reference also crashed there. Decreasing the count to omit only the final record reached
Mission 1 gameplay. The word at record offset `+24` is a **relative offset
from the record to a UTF-16 `.Dxm` name**. Map01's 11,471 records resolve to
148 names. Rebuilding the table elsewhere requires rebasing every such offset.
Tests with that rebasing reached gameplay for both a new streetlight and
removal of object 91.

## Asset mods

Place replacement files beneath `mod/assets/` using the same relative paths
as the extracted disc. For example, `mod/assets/Map01/Map01.xMap` replaces that
file in a staged game tree. The loader copies game files and overrides into a
separate folder, leaving the source intact. This needs roughly the same free
space as the extracted game. Choose a **new**, empty output path for every stage operation.

```powershell
python tools/map_mod.py stage "E:/path/to/extracted" mod "E:/edf2027-stage-001"
edf2027.exe --game_data_root="E:/edf2027-stage-001"
```

`default.xex` cannot be overridden. Map Lab can make same-layout DDS replacements,
scale static DXM model geometry and its matching SSC collision, and patch BVM
strings and supported main-code instructions. Map Lab can also move existing
`.xPath` route points and retarget validated links; adding points or new links
still needs further format work.

The `launch` subcommand stages and starts the game in one step:

```powershell
python tools/map_mod.py launch "C:/path/to/edf2027.exe" "E:/path/to/extracted" mod "E:/edf2027-stage-002" my-scenario.json
```

The launch command uses `--edf_exec_mission`, so its scenario script runs each
time a mission begins and its `requiremission` guard skips other missions.
Do not put extracted game files or staged asset folders in Git.

## Multiple mod packs

`tools/mods.py` loads several mod packs in dependency order. Put each pack in
its own subfolder under a mods folder:

Map Lab's **Mod loader** button opens a window for scanning packs, enabling
them, changing load order, previewing conflicts, staging, and launching EDF2027.
Use **Import .zip** to install a shared pack directly into the selected mods
folder. The ZIP can contain `mod.json` at its root or inside one enclosing
folder. The loader checks the archive paths and manifest, installs the pack
under its manifest ID, then scans and enables it when its required packs are
present. If a dependency is missing, the pack stays installed but disabled
until that dependency is added. An import never replaces an installed pack.
Select a pack and use **Export .zip** to create a shareable archive. Export checks
for unsafe or linked files and writes the finished ZIP atomically. Another
loader can import that ZIP without a copy of the extracted game files.
Required packs are included automatically and shown as **Auto** in the list.
The loader remembers the game, mods folder, executable, enabled packs, and
load order in `%LOCALAPPDATA%\EDF2027\mod-loader.json`. It creates a fresh
staging destination each time and does not save LAN session tokens. Reopening
the loader rescans the saved mods folder and restores the available selections.
It copies files on a
worker thread so the window stays responsive. The same workflow is available
from the command line below.

```text
mods/
  city-remix/
    mod.json
    assets/Map01/Map01.xMap
    scripts/startup.cfg
    scripts/mission.cfg
    scripts/menu/reinforcements.cfg
```

Example `mod.json`:

```json
{
  "format": "edf2027-mod-v1",
  "id": "city-remix",
  "name": "City Remix",
  "version": "1.0",
  "requires": [],
  "menu_actions": [
    {"label": "Call reinforcements", "script": "reinforcements.cfg"}
  ]
}
```

`assets/` paths match paths under the extracted game folder. `startup.cfg`
runs once after launch, while `mission.cfg` runs at each mission start. Both are
optional. The loader combines scripts in dependency order and marks the start
of each pack, so a failed `requiremission` skips only that pack's script. Map Lab
generates `mission.cfg` with a guard for the selected retail mission ID. If several mods
replace the same asset, the later mod wins and the loader reports the conflict.
Optional `menu_actions` point to `.cfg` files in `scripts/menu/`. The loader
accepts up to eight buttons per pack and copies each script into the staged
game folder. The F1 **Map Lab** page displays the active pack's buttons and
runs the selected script in the current mission. Add a `requiremission` line
when authoring a pack by hand; Map Lab adds it for projects it builds.
The two-pack guard was checked in Mission 1: an `M301` pack stopped and the next
`M202` pack ran (`out/native-bridge-run/binding-validation-20261227-030845-0c66227c/game.log`).
The command line also includes required packs automatically from the mods folder.
Missing dependencies, cycles, duplicate IDs, and `default.xex` overrides fail
before staging.
Staging writes `edf2027.mods.txt` in the output game folder so the in-game
F1 **Map Lab** page can list the active packs and their versions.
It also copies each selected pack's `scripts/mission.cfg` into
`edf2027_mod_scripts/<pack-id>.cfg` inside the staged game folder. The in-game
page offers **Run selected pack script** for those packs. This runs that pack's
mission script again in the current mission; repeated spawn commands create
additional waves. Staged map and texture assets still require a game restart.
The loader writes button definitions to `edf2027.menu.txt` and their scripts
to `edf2027_mod_scripts/menu/` in the staged game folder. The in-game page
lists them under **Pack actions**.
On that page, **Browse .cfg** opens a file picker for a Map Lab script export;
**Run script and resume** starts it in the current mission. Map assets still
load from the staged game folder at startup.

```powershell
python tools/mods.py list mods
python tools/mods.py stage "E:/path/to/extracted" mods "E:/edf2027-stage-003" city-remix
python tools/mods.py launch "C:/path/to/edf2027.exe" "E:/path/to/extracted" mods "E:/edf2027-stage-004" city-remix
```
