# tlou-coop v2 (Beta / Early Development)

> ⚠️ **Early development / Beta.** Expect bugs, desyncs, and crashes. Rewritten from scratch based on lessons from the previous version and still under active testing.

Unofficial two-player story co-op mod for **The Last of Us Part I** (PC, Steam build 18995818).
Zero character setup: both players always play as the current chapter's main hero (Joel, Ellie, or Sarah in the Prologue).

## Features (Beta)

- **Steam Lobby**: **MULTIPLAYER** item in the main and pause menus — create a lobby (lobby code is copied to your clipboard automatically), join by code from the clipboard, or invite a friend via Steam. Steam invites are supported too.
- **Partner in your world**: an NPC copy in the chapter's main hero look that follows your partner (walk / run / sprint), crouches, holds their weapon, aims with pitch, shoots, throws items (bricks, bottles, molotovs, bombs), plays medkit healing gestures, and toggles their flashlight.
- **Shared enemies & companions**: enemy damage and kills sync between both players; companion (Tess, Ellie, etc.) and nearby enemy positions gently sync on the guest.
- **Doors, planks, and ladders**: opened doors and moved planks/ladders sync between players.
- **Shared death** (configurable in `tlou-coop.ini`): when one player dies, both reload the checkpoint.
- **Host chapter & difficulty sync**: the guest automatically loads into the host's chapter and plays on the host's difficulty.
- **Auto-update**: signed releases are downloaded at game start; a file with a wrong signature is rejected.
- **Version check**: the lobby warns if both players do not have the same mod version.

## Keys

| Key | Action |
|---|---|
| F7 | Teleport to partner |
| F5 | Load partner's chapter |
| F6 | Disconnect / leave lobby |
| F8 | Without a lobby: search for a Steam friend who also pressed F8 |
| F9 | Make the partner's figure again (it appears by itself); alone: a figure next to you that copies you |
| F11 | Puppet mode on/off: the copy does not walk by itself, it is put exactly where the partner is every frame |
| F10 | Test partner (solo): a figure follows your trail 1 s behind, with your movements 1 s later |

## Install

1. Download `winmm.dll` from Releases (or build it yourself, see below).
2. Place `winmm.dll` next to `tlou-i.exe`:
   `C:\Program Files (x86)\Steam\steamapps\common\The Last of Us Part I`
3. Both players must have the **exact same** version. The mod updates itself: at game start it checks the latest GitHub release, verifies the author's signature and installs it (it starts right away, no restart). Turn off with `auto_update=off` in `tlou-coop.ini`.
4. Uninstall: delete `winmm.dll` from the game folder.

On first run, `tlou-coop.ini` (settings with comments), `tlou-coop.log`, and `tlou-coop-crash.log` (on crashes) are created next to the game executable.

## Build

Requires CMake, Ninja, and LLVM (`clang-cl`), Windows x64. Release builds only.

```
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
cmake --build build
build\unittest.exe
build\netsim.exe
```

- `unittest`: tests lobby codes, packets, ini parsing, partner trail, follow decisions, and NPC spawner selection rules.
- `netsim`: runs two network links over loopback UDP (handshake, poses, reliable events, ping, version mismatch, timeout, fast restart).

## Developer Notes

Architecture details, game RVAs, and lessons from the previous project are documented in [docs/NOTES.md](docs/NOTES.md).

## License

GPL-3.0. Not affiliated with Naughty Dog or Sony.
