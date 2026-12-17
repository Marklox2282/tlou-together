# Notes for developers

The game: The Last of Us Part I, Steam build 18995818, PE timestamp `0x685BEBE1`. All addresses below are RVAs
for that build only; the mod turns itself off on any other build.

## How it is built

| Part | Files | Thread |
|---|---|---|
| winmm proxy, boot, hooks, crash log | `main.cpp`, `proxy/` | DllMain → Boot thread |
| Game access: memory, natives, player, story | `game/engine.*`, `game/spawners.*`, `game/looks.hpp` | script |
| Network: Steam lobby / messages, UDP, protocol | `net/*` | frame |
| Shared state between the two threads | `coop/state.*` | both, one lock |
| The partner's copy | `coop/partner.*`, `coop/follow.hpp`, `coop/trail.hpp` | script |
| Shared enemies | `coop/enemies.*` | script |
| Own player, F7, F5, shared death | `coop/story.*` | script |
| Keys, packets, following the host's chapter | `coop/session.*` | frame (+ script tick) |
| MULTIPLAYER menu item, notes | `ui/menu.*`, `ui/clipboard.*` | game menu / main |

- **Frame hook** `0x11D45C7` (main thread, end of frame): network and keys.
- **Script hook** `0x208BC36` (inside the interpreter's native wrapper): game natives may only be called here.
  It runs many times a frame on several threads; the mod's work runs once per frame, one thread at a time.
- The two threads only exchange copies of structs in `coop/state` under one SRWLOCK.

## Addresses

| What | RVA |
|---|---|
| player handle | `0x5ECAA80` (process id +0x98, locator +0x1B0) |
| level manager | `0x6433130` (levels +0x1E0, count +0x1D8, spawn data +0x100) |
| text lookup (menu text hook) | `0x48EB40` |
| menu item visible | `0x1BFE960` (condition name at +8 == `quit-library`) |
| menu press / done | `0x1C8544A` / `0x1C85F13` (rax == `buttonQuitToLibrary`, r15 = menu, vcall 0x458 = main menu) |
| message box answer | `0x1C86022` (rdi = box id, button at [rsp+0x30]) |
| page stack / message box / box title | `0x236EA68` / `0x127B700` / `0x253ECC0` |
| menu data sources / add | `0x8089550` / `0x25D6390` |

Natives are found by the FNV-1a-64 hash of their name in `.data` records `{object*, hash}`; the function is at
object+8. Call: `fn(ret*, argc, argv*, 0)`, 8-byte slots, floats in the low 32 bits.

## Lessons from tlou-together (do not repeat)

- Never make the copy from a **story character's** spawner: the clone breaks checkpoint saves (assert).
- `t1x-` item arts crash. Cutscene (`igc-`, `movie-`, `continue-`) and posed (sleeping, sitting, corpse) spawners
  are useless.
- `npc-set-demeanor` takes a NUMBER: 0 ambient, 2 aggressive, 3 crouch.
- `npc-teleport-to` crashed inside its state machine: use `set-object-locator`.
- `kill-entity` crashed: an old copy is hidden, unphysicalized and parked 1 km under the level.
- `entity-exists?` is wrong in some places (Jackson): a copy is alive if its locator is readable.
- Don't move anyone during cutscenes; a cutscene position is not a place on the map.
- Player natives crash in the main menu: call them only when the player exists.
- The animation hook (`CreateAnimCmds`, `0x1EF4864`) crashed in the old mod, which rebuilt the list. Now
  (`coop/mirror.cpp`) it follows Twelve Weeks' rule: every command is kept or replaced in place by one
  writing the same pose slot, never deleted. In Part I its second argument is unused: the skeleton is read
  through AnimControl+0x18 -> FgAnimData+0x1B0. The F9 figure has the player's very skeleton.
- Memory reads use `VirtualQuery` with a 1 s region cache (without it ~45 ms per 2 s). No `__try`: it broke the
  engine's fiber threads.
- Release builds only.
- A teleport right after a load (floor not loaded yet) dropped the guest under the map, and the shared death then
  reloaded both in a loop: after F5 the mod teleports only when more than 40 m from the partner.
- Old logs: the copy kept snapping 28–88 m back to its spawner, so the follow logic abandons a spawner after
  3 useless snaps within 30 s of spawning.
- The guest follows the host's chapter only when the chapter **node** differs, at most twice per target: following
  every checkpoint change made both players load each other's checkpoints in a loop.

## Known open problem

`tlou+20AE215`: an access violation while the game hashes a string (rbx = FNV basis) when the copy is active.
Seen in the old mod; the cause is unknown. If it shows up in `tlou-coop-crash.log`, note what the copy was doing.

## Protocol

Protocol 4, magic `TOC2`, fixed 128-byte packets (see `net/protocol.hpp`). The old mod's packets (`T1CO`,
protocol 1–3) are recognised and reported as "another version" instead of being parsed.
