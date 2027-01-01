# Read local EDF 4.1 content

The optional native reader opens a local Windows installation of *Earth Defense
Force 4.1 The Shadow of New Despair*. Keep the original files in place.
EDF2027 still needs its own EDF 2017 data. The two games use different
renderers, actor implementations, ammunition classes and scripting systems.

## Use the local weapon catalog

With the [game build](city-studio-online.md) installed, pass the installation
directory or the path to Root.cpk. For example, in PowerShell run

```powershell
.\edf2027.exe --edf41_root="D:\SteamLibrary\steamapps\common\Earth Defense Force 4.1" --edf_wing_diver=true
```

Open **New Game → Select Mode → Class → Wing Diver**. Choose **Wing Diver
Equipment**, select either slot, switch categories with Left and Right, and
confirm the weapon. Select **Campaign → Mission Selection → Arrival** to
test it. Headquarters equipment still changes the Ranger loadout.

The game reads weapon parameters in the background. The reference installation
has 180 player entries in eight categories. Matching uses the equipment table
and three localized labels to distinguish AI variants. The stock defaults
are Rapier and E1 Plasma Launcher. If the archive is absent, unreadable or
incompatible, the defaults remain available. Check the log for
`Wing armory`, `Wing player`, `Wing archive` and `Wing binding check`.
The two loadout settings accept decimal IDs from the inspector.

```text
--edf_wing_primary=0 --edf_wing_secondary=0
```

Zero selects the default weapon for that slot. A room with custom equipment
needs the same weapon revision on each computer. Networking uses IDs and a
revision computed from gameplay parameters. No installation path, model,
script or texture is transmitted.

## What happens in a mission

Hold the bound jump control to fly. Steer with the movement controls and
release jump to coast. Emptying the plasma bar disables thrust and charging.
Loaded magazines remain usable. Recharge continues during powered flight and
weapon charging. The 60 Hz budget returns 6% per second normally and 12%
during emergency recovery. Holding thrust costs 15% per second before
recovery. Starting full and using no weapon energy gives about 11.1 seconds
of thrust. A depleted bar takes about 8.3 seconds to refill. Charges are
paid in slot order. A single Gungnir charge can span seven full emergency
cycles. These rules follow the [Wing Diver guide](https://steamcommunity.com/sharedfiles/filedetails/?id=1139318531)
and the [EDF 4.1 weapon reference](https://w.atwiki.jp/edf41/pages/33.html).
Use `--edf_wing_trace=true` to log live measurements.

This is an experimental gameplay mod. Flight forces and collisions run in
the EDF 2017 soldier simulation. The weapon path sets numerical parameters
on EDF 2017 weapon objects. Bullet behavior, homing, secondary fire, cluster
effects, visuals and sound can differ from EDF 4.1. With a readable local
`Root.cpk`, the native renderer draws the archived `PaleWing.mdb` mesh and its
bound DDS diffuse textures in place of the EDF 2017 soldier body. It samples
the matching original `CAS`/`CANM` motion for idle, forward walk, forward run
and neutral flight. Other motions currently use those limited states. The
game's soldier simulation and gameplay collision remain authoritative. The
EDF 2017 weapon meshes and face attachments are hidden on a successful Wing
draw because their Ranger poses do not line up with the imported rig. The
selected EDF 4.1 weapon MDB and its diffuse textures are read from the same
local archive and attached to the animated right-hand bone. The starter Rapier
and E1 Plasma Launcher have been checked in game. Weapon firing still works,
although the old firing socket can place effects near the upper torso. The
map, shader and effect readers still report metadata and do not execute the
EDF 4.1 scripts or shader programs.

## Run the inspector independently

The content tools need CMake 3.25 or later and a C++23 compiler. This target
builds without ReXGlue, a GPU, a game installation or the multiplayer SDK.

```powershell
cmake -S . -B out/content -G Ninja -DEDF2027_CONTENT_ONLY=ON -DCMAKE_BUILD_TYPE=Release
cmake --build out/content
ctest --test-dir out/content --output-on-failure

$game = "D:\SteamLibrary\steamapps\common\Earth Defense Force 4.1"
$scan = ".\out\content\edf_content_scan.exe"
& $scan --class PaleWing --model PaleWing.mdb --armory --maps --shaders "$game\Root.cpk" "$game\Chunk01.cpk" "$game\DX11.cpk"
& $scan --model PaleWing.mdb --model-layout --model-bones --motion-clips "$game\Root.cpk"
& $scan --equipment "$game\Root.cpk"
& $scan --actors "$game\Root.cpk"
& $scan --class GiantSpider "$game\Root.cpk"
& $scan --find PaleWing "$game\Root.cpk"
```

| Option | What it checks |
| --- | --- |
| `--class NAME` | Scene class, fixed AI equipment, model references, distance thresholds, motion path, bindings and attachments |
| `--model NAME.mdb` | Local resource group, table bounds, mesh indices, bones, materials, texture links and candidate motions |
| `--model-layout` and `--motion-clips` | Vertex semantics for each mesh and original named motion clips for the selected model |
| `--model-bones` | Ordered skeleton bones and player attachment targets for the selected model |
| Both together | Named action and gesture matches, attachment links and model variants for the selected player |
| `--armory` | Weapon counts, revision, model references and muzzle texture headers |
| `--equipment` | Armory plus a tab-separated list of IDs, names and numerical parameters |
| `--maps` | MARC member tables, MAPB levels and RMP placement groups, including embedded route files |
| `--shaders` | Program count by rendering pass and shader stage, checked as data |
| `--find TEXT` | Case-insensitive search by indexed resource name, file, offset and decoded size |

### Reading the results

The filename is **PaleWing.mdb**. The reference data contains a standard
model, two lower-detail versions, and a separately named high-detail file.
The inspector checks decoded bytes before reporting an identical variant.
It preserves references to unavailable light variants as unresolved.

Names such as `motion@1474943940` are inferred record labels with byte offsets.
The player definition supplies the logical CAS path. Motion candidates must
share at least 90% of the model's bone names, then matching action labels
and overlap determine the strongest candidate. Gesture names also occur on
unrelated skeletons. An unmatched name is reported instead of accepting an
unrelated rig. A control can refer to a bone through the MAB attachment
table. The scanner follows that link before counting a match.

All counts describe recognized records in the selected files. The scanner
checks bounds and decompression limits and rejects changed sources. It
does not write game data, export assets or execute archive code.
