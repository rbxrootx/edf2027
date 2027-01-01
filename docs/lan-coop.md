# Online and LAN co-op

Each player runs EDF2027 locally with an independent camera, controller or
keyboard, audio and saves. One PC hosts the mission. You can play without
Tailscale or another VPN. Each player supplies their own local EDF 2017 game
data and runs the same multiplayer build. Players using the optional EDF 4.1
catalog supply their own local installation. The room and relay distribute
no games, models, textures, other art, audio, scripts or mods.

## Set up both PCs

1. Use **Select Mode → Class** to choose Ranger or Wing Diver. For a custom
   Wing Diver weapon, make sure both PCs have the matching local catalog.
   Choosing both default weapons also works if one player has no catalog.
2. For mods, use **Play online** in the mod loader on both PCs. Open it
   from Map Lab or with `python tools/mod_loader_ui.py`. Choose the same
   mods and order. The launcher compares a fingerprint
   of the loaded content without sending mod files or local paths.
3. In **Multiplayer → Online Co-op**, one player chooses **Host Game** and
   the other chooses **Join Game**.

## Choose the network route

| Route | What the host uses in **Paste Address** | Network requirement |
| --- | --- | --- |
| Same LAN | The host PC's LAN IPv4, such as `192.168.1.10` | Guest can reach host on UDP 27717 |
| Direct internet | The host's reachable public IPv4 or DNS name | Inbound UDP 27717 reaches the game PC |
| Private relay | The full `edf-relay://` ticket from the script below | Both PCs can send UDP to a reachable relay |

The default game port is **UDP 27717**. **UDP 27718** is for optional LAN
discovery. Invites work without discovery. The default private relay listens
on **UDP 27719** on the relay machine. A relayed game binds the host's game
server to loopback. Both PCs need outbound UDP to that relay, and neither PC
needs a public game port.

The LAN address shown by default may already be correct. Paste the reachable
address if the host has multiple adapters. `127.0.0.1` works only on the same PC.
For a direct internet connection behind a router, the host needs a reachable
public IPv4 and a UDP port forward to the game PC. The invite can specify
`hostname:external-port` when that port maps to local UDP 27717.

### Private relay for restrictive home networks

If neither PC accepts inbound connections, run one relay per pair on a
separate machine with reachable UDP, such as a server you administer. It needs only Python 3.10+ and the relay script.
Replace the example DNS name with that machine's reachable IPv4 or DNS name.

```sh
python tools/coop_relay.py --advertise relay.example.org --port 27719
```

The script prints a private ticket. Give the **host** that ticket. The
guest needs the separate invitation generated inside the game. Both game
clients contact the relay outbound. Keep the script running during play.
Restarting the relay issues a new ticket. A public relay service is not
included. The separate optional server directory also defaults to UDP 27719,
so give them different ports if they run on the same address.

## Join and deploy

1. The host uses **Paste Address** as needed, chooses **Create Room**, then
   **Copy Invite**. Send that link privately to the other player.
2. The guest copies the full `edf://` or `edf+relay://` link, chooses
   **Paste Invite**, then **Connect**. Wait for both names in the lobby.
   On a controller, **X** pastes on the Host and Join pages. **A** accepts
   a selection and **B** goes back. **Ctrl+V** also pastes on either page.
3. Both choose **Deploy**, then select the same mission and difficulty.
   Use the ordinary single-camera campaign route. The in-game **Split Screen**
   option is for two local controllers.
4. The teammate panel should show the other player's name, class and health.
   On mission changes, both players should return to mission select and choose
   the same next mission. The game gates network actions by mission and host
   generation. It does not control the other player's menus.

## What to expect

The host simulates both native soldiers, including movement, weapon fire and
damage. The guest keeps local input prediction and receives corrections for
the owner and a second soldier representing the host. Both players can use
different classes and loadouts. Pick Ranger equipment in the ordinary
campaign equipment screen. At deployment, each PC resolves the selected
pair from its own local catalog and builds native weapons for the other
soldier. Wing Diver gear uses its own catalog identifiers. The guest's
weapon choice does not unlock equipment or mark it as used on the host's
profile. Leave and rejoin to change a locked class or custom Wing loadout.

Matching mission ants receive position and health updates and reliable
removals. The host also sends a reliable record of destroyed map objects,
including buildings. A late joiner replays that history after loading.
Debris, effects, other campaign enemy types, vehicle motion, scripted
events and progression can still differ. The online mode is experimental.

### Custom enemy waves

Deploy both players into the same mission. On the host, try these console
commands, one line at a time. The numbers after each type are enemy count
and distance in meters.

```text
spawn ant 6 40
spawn spider 4 45
spawn ufo 2 48
```

Both players should see the same wave. To clear the surviving spawned
enemies, run `killall spawned remove` on the host. This leaves ordinary
mission enemies alone. Tank placement via `place tank` also appears on the
guest. Driving and vehicle physics remain local.

Use identical mod content on both PCs. The guest suppresses duplicate
console spawns and wave clears in a matching session. The game exchanges
a type identifier and a position for each replicated enemy or tank. It
never sends the host's console commands, scripts or files to the guest.
Other script actions, timers and objectives still run independently.

## Verification and remaining limits

Two separate game processes with isolated saves ran Mission 01, Arrival
(internal M202) on one Windows PC. Direct loopback and a local UDP relay
both worked. The relay test drove the native Host and Join menus with
scripted controller input. The test passed the generated invite through
private shared memory and left the desktop clipboard untouched. A separate
network test checked roster classes and inactive lobby status on both
clients after a mission ended.

In the delayed relay run, each direction added 32–48 milliseconds and
67 of 6,736 relay packets were dropped. The Ranger and Wing Diver both
deployed. The guest flew, fired, changed weapon and took damage. The two
simulations ended with the same Wing Diver position, health and magazine.
A second run with the local weapon catalog and matching mod fingerprints
dropped 68 of 6,557 packets on the same delay settings. Both machines were
simulated as separate processes. The guest and host reported the same
LAZR-197 ammunition count (653 of 1,000) and final Wing Diver positions
within one centimetre. All 12 practice enemies and the shared tank appeared
on both clients. A separate map test
matched all 16 building and 30 field-part collapses. Some small props
had no matching live target when an event arrived.

A particular router, carrier network or firewall can still block a connection.
Use a reachable host or private relay.
For a two-PC check, compare the lobby names, mission and teammate health,
then move each controller independently, switch weapons and try the small
custom wave above. Testing on two physical PCs over the public internet and a
full campaign playthrough remain outstanding.

## Troubleshooting

- **Waiting for relay partner** means the other PC has yet to register using
  that same relay ticket. **Relay unavailable** means the relay has not
  answered recently. Check the advertised address, UDP port and running script.
- For a mod mismatch, start with the same unmodified build on both PCs, then
  re-enable identical mods. For a catalog mismatch, equip the two default
  Wing Diver weapons before rejoining.
- After a crash, allow eight seconds for a private relay seat to expire.
  A clean exit releases it immediately when both ends use this version.
- If you see two half-screen views, leave local split screen and choose
  **Online Co-op**. The LAN stream tool described below also shares a
  split-screen game.

## Legacy split-screen LAN stream

Use **Host LAN stream** and **Join LAN stream** only to stream one copy
of the game over a trusted local network. This shares the host's video,
audio and second controller. **F4** switches the guest view between the
full menu and the right half of the screen. **F11** toggles fullscreen.
The streaming ports are separate from online co-op.

### LAN stream host

Build EDF2027 from this source tree; the published `0.3.1-beta` build predates
the network input hook. Host-only changes can use the checked-in codegen build
mode in [building.md](building.md). For the easiest setup, open Map Lab's **Mod
loader** (or run `python tools/mod_loader_ui.py`), choose the extracted game
folder and the rebuilt `edf2027.exe`, then click **Host LAN stream**. Select mods
first if both players should use a custom map. The loader generates a fresh
session token, starts the video and audio hosts, launches the game, and copies the guest
join command to the clipboard. The host invite window lists likely local IPv4
addresses; choose or type the address the second PC can reach, then choose
**Copy invite** again. Clicking **Host LAN stream** while the session is running
reopens that invite window. With no mods selected it uses the extracted game
folder directly. Both streams stop when the game exits. Keep the loader
process open while playing.

For manual setup, start the new executable with:

```powershell
edf2027.exe --game_data_root="E:/path/to/extracted" --edf_net_pad_port=34817 --edf_net_pad_token=0123456789abcdef --edf_net_audio_port=34819
```

Start video sharing in a second terminal on the host:

```powershell
python tools/lan_video.py --port 34818 --token 0123456789abcdef
```

Start the audio relay in a third terminal:

```powershell
python tools/lan_audio.py --port 34820 --ingest-port 34819 --token 0123456789abcdef
```

The relay receives game audio on localhost UDP 34819 and serves an authenticated
guest stream on TCP 34820. The native
game sends only its mixed audio to the local relay; no system audio is captured.

Allow TCP 34818 and 34820 and UDP 34817 on the local firewall. UDP 34819 is
bound to localhost only. The host needs Python,
Pillow and pywin32 for window capture (`python -m pip install pillow pywin32`).
Use a fresh random 16 digit hex token
per session, for example `python -c "import secrets; print(secrets.token_hex(8))"`.
The port and token are launch-only options and are omitted from saved settings.
Check the host address in the invite if this PC has multiple network adapters.

### LAN stream client

Connect an XInput-compatible controller to the second PC. Open the mod loader
(`python tools/mod_loader_ui.py`) and click **Join LAN stream**. Paste the complete
join command copied by the host, choose the controller slot, then click **Join**.
The guest client opens its own video and audio window. The invitation is used
for that session and is not saved in loader preferences.
The window reports **Video**, **Audio**, and **Controller** separately. Video
and audio reconnect if the host stream closes and returns; player 2 input is
sent only after the guest receives a video frame. If the chosen XInput slot has
no controller, the Controller line says which slot to connect. Closing the
guest window stops all three channels.

The command-line client is also available:

```powershell
python tools/lan_client.py 192.168.1.10 --token 0123456789abcdef
```

Replace `192.168.1.10` with the host's LAN IP and use the same token. The client
needs Python, Pillow and sounddevice (`python -m pip install pillow sounddevice`).
`--slot 0` uses its first XInput controller; slots 1–3 are available.
`--video-port`, `--audio-port` and `--pad-port` select nondefault ports.

Connect the client before choosing a game mode on the host. On the host choose
**Multiplayer → Split Screen**. When the game says “Press START on Player 2's
Xbox 360 Controller,” press Start on the client's controller once. Then choose
Mission 1 and its difficulty on the host. The second player must remain
connected during play. The same join path also works with a local second
controller when the LAN client is not running.

The game hook uses the newest valid player 2 packet received in the last
500 ms. Invalid token, malformed, old and oversized packets are ignored. With
no fresh packet it falls back to local player 2 input. The host's existing
controller remapping and menu input routing still run after the remote state is
inserted. After the 500 ms timeout, a client that restarts with sequence zero
can reconnect using the same session token.

Map Lab `waitnear` and `whennear` zones check every live player object, so either
co-op player can trigger a custom map wave. This native change builds; a targeted
two-player game check could not navigate into a mission on the locked desktop,
so that trigger path still needs an in-game playtest.

### LAN stream testing and limits

- LAN video is JPEG at 15 FPS by default. Audio is uncompressed 48 kHz stereo
  PCM; expect roughly 1.5 Mbit/s plus framing and network overhead.
- The video, audio and input channels are not encrypted. Keep them on a trusted LAN;
  only use these streaming ports between trusted machines.
- A rebuilt executable was tested against extracted game assets on 2026-12-27.
  An authenticated synthetic player 2 stream pressed Start at the game's
  Cooperative Play prompt. Mission 1 reached gameplay with two soldiers and
  two side-by-side player views. The log is
  `out/native-bridge-run/binding-validation-20261227-024511-594ec411/game.log`.
  A two-PC session with an actual second controller and the video client still
  needs a playtest.
- The wire protocol, Windows UDP receiver on loopback, screenshot capture,
  video authentication, audio authentication, and frame streaming have independent tests. The
  published build's actual Direct3D window was captured successfully with the
  video host method. The new mod-loader host path was also smoke-tested locally
  with the rebuilt executable: it launched the game, authenticated a loopback
  video client, delivered a JPEG frame, and stopped the server after game exit.
- A local game run delivered 3,000 PCM frames through the authenticated audio
  relay; 1,551 contained nonzero samples. No host system audio was recorded.
- A combined loopback run launched the staged City Ambush map through the LAN
  host, connected authenticated video and audio clients, and sent remote player
  2 input throughout Cooperative Play. Mission 1 reached split-screen gameplay
  with two live player objects. The client received 4,431 JPEG frames and
  56,048 PCM frames. The custom mission script spawned two ant waves and a
  spider wave with zero creation failures before the 300-second test deadline.
  Evidence is in `out/map-lab-runtime/lan-city-delayed/game.log` and
  `out/map-lab-runtime/lan-city-delayed/snap-280.jpg` (local, ignored artifacts).
  The final UFO wave was not reached before that deadline; it was verified in
  a separate staged single-player run. A two-PC session with a physical guest
  controller and the guest window still needs a playtest.
- For map mods, both players view the host's game and its staged assets. The
  client does not need a second copy of the game for this prototype.
