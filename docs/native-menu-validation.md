# In-game menus and controller validation

The Windows native build with `EDF2027_BUILD_MULTIPLAYER=ON` uses EDF’s own
window state, controller events and mission data. The presentation code draws
into the game's existing UI layer. It loads the installed XUI archive, system
textures and mission previews at runtime. The test needs no copied images or
extra artwork.

## Finding the controls

- Open **New Game → Select Mode**. Up from Campaign wraps to Class.
  Choose Ranger or Wing Diver and press A to confirm. B returns to Select Mode
  with Class highlighted. Down wraps to Campaign.
- Use **Class → Wing Diver Equipment** for the two Wing slots. Left and Right
  cycle populated categories. A opens a confirmation. B there returns to the
  same category without equipping. B again returns to the chosen slot.
- Headquarters shows the active class. **Equipment Selection** there still
  edits Ranger weapons. Select a class and both weapons before joining a room.
- **Y** in Select Mode opens Operations. Back from Map Lab or Graphics returns
  to the same row. **X** pastes an address or invitation on Host or Join.
- The default keyboard equivalents are Space for A, Backspace for B, Tab for
  Y, R for X and Enter for Start. The binding rows in Player Settings consume
  the next controller button for assignment. Highlight **Return** to leave
  without changing a binding.

## Replaying the controller smoke test

From the repository root, use an English game data directory with the normal
first-run flow. Use a Windows native build that includes the front end.
Disconnect other controllers or leave them idle. The scripted device shares
player one with a real pad.

```powershell
.\tools\test-native-menu.ps1 -GameData 'D:\Games\EDF2017\extracted' -Executable '.\out\build\win-amd64-release\edf2027.exe' -Height 720
```

Use `-Height 1080` for the second size. The command delegates to the existing
binding-validation launcher, uses a fresh save and local profile, disables
keyboard input, and starts with Ranger. It requests a normal exit after
150 seconds of simulation time. Loading can increase wall time. The test
doesn't take screenshots, open a network room or use the desktop clipboard.

The [40-event input file](../tools/native-menu-navigation-input.txt) drives
the following route. The script checks 28 ordered log entries, including the
equipment and class of the deployed soldier.

| Simulation time | Expected behavior |
| --- | --- |
| 6–20 s | Start, first-run confirmation, Main Menu and Select Mode |
| 23–36 s | Y, Graphics, Back, Map Lab, Back, then Select Mode |
| 37–59 s | Select Wing Diver, switch weapon category, cancel, and return one page at a time |
| 60–76 s | Campaign, Headquarters, Ranger equipment, then the same Headquarters row |
| 79–93 s | Enter and leave Mission Selection, then launch Arrival on Normal |
| 93–118 s | Skip the intro, retain both starter weapons, open Pause |

To recheck a finished run without launching EDF, pass its log path. The log
needs `EDF_STYLE_TRACE=1` and `--edf_wing_trace=true`. The launcher sets both.

```powershell
.\tools\test-native-menu.ps1 -Log 'D:\Runs\menu\game.log'
```

A mismatch reports the last successful checkpoint count and the missing
pattern. Check the first divergent page before adjusting timing. A seeded
save, a different language or an early physical pad input can alter the route.

## What has been checked

| Surface | Verification |
| --- | --- |
| Start, confirmation, Main Menu, Select Mode, Operations, Class, Headquarters, Ranger equipment, mission, difficulty and pause | Live controller route with game logs |
| Both Wing weapon slots, Ranger weapon categories, player settings, graphics options, Map Lab, deployment and loading | Additional live controller runs and visual review |
| Host, Join, private invite copy and paste, lobby and teammate HUD | Two local game processes using separate profiles and a test-only shared invite channel |
| HP, maximum HP, Wing energy, ammunition, keyboard prompts and long co-op labels | Offline layout checks at 1280×720 and 1920×1080 with both prompt styles |
| Save and load, battle options, mission results, defeat, notice and basic controller scheme | Offline window fixtures only. Live transitions still need checking |

The offline review measured 54 page and value combinations per size and
prompt style against the project's fonts. It checked text widths, overlap
and canvas bounds. The controller smoke test checks game behavior and logs.
It cannot detect text clipping or verify the final pixels. When adjusting
spacing, inspect both sizes with a long weapon name, four-digit ammunition,
long lobby names and a full HP meter.

Leave the retail display in control for unfamiliar dialogs, movies, local
second-pad assignment, unsupported two-column layouts and vehicle HUDs.
The radar, reticle and loading illustrations remain live game elements.
Local co-op tests cover interface behavior only. Internet reachability and
gameplay synchronization require separate [multiplayer validation](multiplayer.md).
