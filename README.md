# tlou-together

Experimental two-player story co-op for **The Last of Us Part I** (PC, Steam).

> tlou-together is an unofficial fan project. It is not affiliated with, endorsed by or sponsored by
> Sony Interactive Entertainment or Naughty Dog. "The Last of Us" is a trademark of its owners. You
> need your own legitimately purchased copy of the game (Steam). This repository contains no game
> files and no assets taken from the game.

Based on the reverse-engineering and approach of [TLOU2-Coop](https://github.com/cheese123113/TLOU2-Coop)
(GPL-3.0), which builds on [Twelve Weeks](https://github.com/kelliex3/Twelve-Weeks)
([twelve-weeks.com](https://twelve-weeks.com/)); the partner's animation replay is their method,
ported to Part I. Licensed GPL-3.0.

**Status: early test builds.** Expect bugs and crashes. Works only with Steam build 18995818 of the game.

## What works

- **Your partner in your world** as a figure that plays their exact animation: walking, running,
  crouching, jumping, aiming - the same animation their game plays, sent about 30 times a second.
  It appears by itself when you are connected; where the game cannot make it, an NPC copy that
  walks after your partner stands in.
- Both players are always the chapter's hero (Joel, Ellie, or Sarah in the Prologue).
- **Steam lobby** from the game's menu (**MULTIPLAYER**), by invite or by code; no port forwarding.
  Players with different mod versions are told so and not connected.
- **The guest follows the host**: loads the host's chapter and plays on the host's difficulty.
- **Shared enemies**: an enemy you hurt or kill is hurt or killed in your partner's game too; the
  host's companions and nearby enemies are gently kept in place on the guest.
- **Shared world**: opened doors and moved planks/ladders; throws (bricks, bottles, molotovs, bombs).
- **Shared death** (optional): when one player dies, both reload the checkpoint.
- **Auto-update** from this repository's releases; every update is signed and checked.

Not yet: the partner's weapon in the figure's hands, synchronized cutscenes, items.

## Install

1. Download `winmm.dll` from the [latest release](../../releases/latest).
2. Steam > Library > The Last of Us Part I > Manage > Browse local files. Put `winmm.dll` there.
3. Later versions download themselves at game start and start right away (`auto_update=off` in
   `tlou-coop.ini` turns that off). Both players need the same version.

Uninstall: delete `winmm.dll` (and the `tlou-coop.*` files) from the game folder.

## Play

Main menu (or pause menu) > **MULTIPLAYER** > **Create lobby**: the lobby code (e.g. `0D7C-RFW-K3P9`)
is copied to your clipboard; send it to your friend, or **Invite** opens the Steam invite window.
Your friend copies the code and picks **Join by code** (or accepts the Steam invite). The last part of
the code is a secret: only people with the whole code or your Steam friends can connect.
The host starts the story; the guest is loaded to the same place by itself.

| Key | Action |
|---|---|
| F7 | Teleport to your partner |
| F5 | Load your partner's chapter |
| F6 | Disconnect / leave the lobby |
| F8 | Without a lobby: connect to a Steam friend who also pressed F8 |
| F9 | Make the partner's figure again; alone: a figure next to you that copies you (F9 again removes it) |
| F10 | Test partner (alone): a figure follows your trail 1 s behind with your movements |
| F11 | Puppet mode for the NPC copy (it is put exactly where the partner is) |

Settings: `tlou-coop.ini` (created next to the game on first run, with comments).
Logs: `tlou-coop.log`, and `tlou-coop-crash.log` after a crash, in the game folder.

## Build

Needs CMake, Ninja and LLVM (clang-cl), Windows x64. Release builds only.

```powershell
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
cmake --build build
build\unittest.exe
build\netsim.exe
```

`unittest` tests lobby codes, packets, the animation list check, ini parsing, the partner's trail and
follow decisions, and spawner choice; `netsim` runs two network links over loopback UDP (handshake,
poses, events, animation lists, ping, version mismatch, timeout, restart). Releases are made with
`python tools/release.py` after raising the version in `src/version.hpp`; it signs with the
maintainer's private key, which is never in this repository.

Architecture, game addresses and lessons learned: [docs/NOTES.md](docs/NOTES.md).
