# Building debris with Box3D

The Windows native full-frame renderer uses [Box3D](https://github.com/erincatto/box3d) to animate nearby broken buildings and street props. It is enabled by default. Launch with `--edf_box3d=false` to use the original destruction animation throughout.

## Try a street collapse

Use a solo test profile. The console flags the run as using cheats. Add these options to an existing launch command, replacing the example script path with the path to your checkout.

```text
--edf_box3d=true --edf_debris_trace=true --edf_exec="C:/path/to/edf2027/tools/console/box3d-range.cfg"
```

Start **Mission 1, Arrival** and look down the street. The script checks for mission M202, waits five seconds after its initial settling period, destroys nearby objects within 120 m, then triggers eight explosion effects near the player. You can keep playing afterward. Restarting the mission restores the map.

For a quick manual test in a mission, press the backtick key and enter `destroy radius 50`, then `effects 8 15 8 4`. The second command only creates effects. It can throw loose debris without dealing additional gameplay damage.

## What moves

* The game decides when a structure breaks and when its rubble expires. The integration leaves gameplay and networking unchanged. Each client simulates the visual rubble locally, so positions can differ between screens.
* The simulation uses the game's rigid mesh bounds and pose matrices. Sections of a broken building can spin independently, fall under gravity, strike nearby intact buildings, bounce off the ground, collide with other loose pieces and settle. The renderer interpolates their poses between simulation updates.
* Explosions push nearby rigid bodies according to shape area and distance. Their visual effect scale estimates the radius. For diagnostics, up to four strong ground contacts per update expose their position, tick and impact strength.
* Intact buildings use oriented collision boxes inset from their visibility bounds. The street is a flat proxy at the local foundation height, suitable for the city demo. Uneven terrain, open interiors and slopes can show gaps or overlap. Falling sections do not change player movement, damage, cover or enemy navigation.
* The current limits are 160 active dynamic bodies, 80 newly created bodies per update and 48 standing building proxies. Nearby building sections have priority, with space reserved for street debris during large collapses. Distant, unsupported and over-budget meshes continue to use EDF's animation. The solver runs at 60 Hz with two substeps and catches up at most four simulation ticks per frame.

## Diagnostics

`--edf_debris_trace=true` logs `Box3D tick` records with active and awake bodies, building sections, ground and object contact hits, blast impulses, standing building count, deferred or skipped items and CPU time in milliseconds for the physics update and render snapshot. This time excludes general rendering, original game logic and GPU work. Turn off tracing when benchmarking normal play.

For a scripted collapse, run the report after the final mark. Give it the log from one run, including any rotated files in chronological order. Omit `--check-range` for normal gameplay.

```powershell
python tools/box3d-report.py edf.log --check-range
```

The range check verifies active building sections near intact buildings, at least eight blast impulses, zero rejected impulses, and hard ground impacts above 2 m/s. It checks per-update ceilings for dynamic bodies, their creation, standing colliders, catch-up ticks and explosions. The timing percentiles cover only updates with active debris.

Build and run the self-contained checks in a configured Windows test build.

```powershell
cmake --build out/build/win-amd64-city --target edf_debris_tests
ctest --test-dir out/build/win-amd64-city -R "^edf_debris_tests$" --output-on-failure
python -m unittest tests.test_box3d_report
```

The tests use synthetic geometry. They cover reflected and offset meshes, airborne collisions, sleeping bodies, blast response, event overflow, delayed geometry, collision with standing structures, repeated views, pose history, retirement, address reuse, four collapsing buildings and a 620-object load test.

The vendored source and version are recorded in [third_party/box3d/ORIGIN.md](../third_party/box3d/ORIGIN.md). See the [Box3D and embedded dependency notices](../LICENSES/Box3D.txt).
