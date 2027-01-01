# City Studio and online co-op

This Windows branch adds an in-game class selector, weapon loadouts, a
practice range, map tools, two-PC co-op and optional lighting upgrades.
The game needs a local USA/Europe EDF 2017 disc dump. Keep the original
game data separate from the build.

## Play

1. Use the Windows build from this branch. Start `edf2027.exe` and choose
   your EDF 2017 data at first launch. To use an existing extraction,
   pass `--game_data_root="D:\Games\EDF2017\extracted"`.
2. In **New Game → Select Mode**, choose **Class** to switch between Ranger
   and Wing Diver. Set Wing equipment on the same page. The airborne class
   uses movement hooks and a shared charge bar. A [local EDF 4.1 catalog](local-content.md)
   enables the full weapon list and renders the archived Wing Diver character
   model, diffuse textures and selected original motion clips.
3. For a short test use **Map Lab → Proving Ground**, then choose **Arrival**
   and a difficulty. Press **F3** in the street. For a fight with timed
   reinforcements choose **City Ambush** on Arrival.
4. For two PCs, use **Multiplayer → Online Co-op**. Create a room and send
   the invitation privately. The guest pastes it in Join Game. Both players
   deploy to the same mission and difficulty. Follow the
   [network guide](lan-coop.md) for LAN, direct internet and relay setup.
   Online play remains experimental. Vehicle movement, some mission objects
   and progression can diverge.

The native UI uses retail window state and local XUI resources. Some windows
remain retail. See [menu controls and test coverage](native-menu-validation.md).
Use **F1** for settings and **F2** for the performance overlay.

## Edit the city

**F3** places disc objects on the ground ahead of the active camera.
Use the side and turn controls to arrange objects. Closing F3 restores
movement. Successful placements are written to `map-lab-placements.cfg`
in the current user profile. Use **Import 3D** in the desktop editor to
bring them into the project.

For building selection, mesh dragging, a wave timeline and terrain checks,
open the [desktop editor](map-modding.md). From a source checkout run

```powershell
python -m pip install panda3d
python tools/map_editor.py
```

Use **City Studio 3D** to load an extracted map or a saved project.
The desktop view uses local geometry and textures. Check the result
inside EDF2027 for final lighting, gameplay and collision. The
[City Ambush walkthrough](city-demo.md) describes building the separate
demo project and its mod pack.

## Graphics

The native D3D12 path supports several independent options. Set them at
startup to compare the same mission and output resolution.

| Launch argument | Effect |
| --- | --- |
| `--edf_remaster=false --edf_raytracing=false --edf_dlss=off` | Disable the new color treatment, ray queries and NVIDIA reconstruction |
| `--edf_remaster=true` | Scene filtering and color treatment before the HUD |
| `--edf_raytracing=true` | Use DXR 1.1 ray queries for sunlight shadows and nearby occlusion on supported rigid geometry |
| `--edf_dlss=dlaa` | NVIDIA native-resolution antialiasing in an NGX-enabled build |
| `--edf_dlss=quality` | NVIDIA Super Resolution in Quality mode in an NGX-enabled build |
| `--edf_box3d=false` | Use the original debris animation throughout |
| `--edf_stream_cache=false` | Disable the optional warmup of local game files |

Ray queries cover a subset of the scene. Skinned characters and effects
are outside that geometry set. The NVIDIA path uses the official Super
Resolution API. Frame generation and neural relighting are outside this
integration. Check startup and runtime logs for actual activation or fallback.
Destruction can still spike frame time on busy streets. The
[Box3D notes](box3d.md) explain which motions are cosmetic and how to time them.

## Build this branch

Use the [Windows prerequisites and ReXGlue SDK](building.md). From a
Visual Studio x64 developer shell with Clang and Ninja on PATH, the existing
tracked guest code supports the following host build. Point `rexglue_DIR`
to your installed SDK's CMake package.

```powershell
cmake -S . -B out/build/city -G Ninja `
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ `
  -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG" `
  -DEDF2027_USE_TRACKED_CODEGEN=ON -DEDF2027_BUILD_MULTIPLAYER=ON `
  -Drexglue_DIR="C:/rex/sdk_ffx/win-amd64/lib/cmake/rexglue"
cmake --build out/build/city --target edf2027 edf_content_scan --parallel 4
```

The optional ray pass uses Windows SDK DXC with shader model 6.5 support.
For optional NVIDIA integration pass
`-DEDF_NGX_SDK_DIR="D:/SDK/DLSS"` at configuration. The directory must
contain the official x64 headers, import library and release runtime.
The SDK and runtime are excluded from the repository. A build without
the SDK supports the native graphics path. Disabling the multiplayer
build also disables the extended menu hooks.

For a complete native test run build all targets first.

```powershell
cmake --build out/build/city --parallel 4
ctest --test-dir out/build/city --output-on-failure
```

The [content-only build](local-content.md) runs independently. For
a dedicated server see the [multiplayer overview](multiplayer.md).
Keep every server identity private. Give each host a fresh local identity
and never reuse one from a public branch.
