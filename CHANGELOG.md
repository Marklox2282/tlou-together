# Changelog

## Unreleased

- The partner is the figure without an NPC, made by itself (no F9): it plays the partner's exact
  animation. The old NPC copy (walks by itself, jumps to catch up) only where the game makes no figure.
- F10 test partner: the figure follows the own trail 1 s behind with the own animation 1 s later, as a
  partner over the network would.
- The lobby window updates while open.
- F9 again removes the figure.
- Fixed: the figure stayed (and copied the own player) after F10 off or the partner leaving; a removed
  figure left its collision behind.
- Fixed: the partner's figure is made again when the partner changes look or hero.
- Fixed: a clip made for another skeleton is never played on the figure (could crash the game).
- Fixed: the lobby window is no longer updated after it was closed with Esc.

## 1.2.0

- F9: a figure made without any NPC that plays exactly the partner's animation (the game's animation
  command list, clips sent by name and looked up in the receiver's game). Alone, it stands next to the
  player and plays the player's own animation. Method from Twelve Weeks / TLOU2-Coop (GPL-3.0).
- New variable-size network message for the animation list (~1.4 KB, 30/s); every received list is
  checked (header, terminator, command sizes, every pose slot index) before the game sees it.
- Fixed: the test copy (F10) stopped making and hiding copies every 1.5 s where every spawner holds its
  copy far away (it lagged the game); it now waits 20 s after 3 such copies.
- Fixed: an F9 experiment could crash the game.

## 1.1.0

- Auto-update: at game start the mod checks the latest GitHub release, verifies the ECDSA signature and installs the new winmm.dll; it starts without restarting the game (`auto_update=off` in tlou-coop.ini disables it).
- The partner's copy no longer borrows living residents of the level (it could hide a story NPC under the map).
- Fixed: the guest could restart a chapter load that was still in progress when the host entered a cutscene.
- Network packets with non-finite coordinates (NPC positions, planks, throws) are ignored.

## 1.0.0-beta — 2026-12-02 (Early Development)

Rewritten from scratch in a clean codebase, based on what worked in tlou-together 0.43. Early beta — expect bugs and ongoing work.

- Steam lobby by code or invite; MULTIPLAYER item in the game's menu (English and Russian).
- The partner as an NPC copy: follows (walk/run/sprint, settle, pull, snap), crouch, weapon, shooting, flashlight,
  outline.
- Shared enemy damage and kills; shared death (optional).
- F7 teleport, F5 load the partner's chapter; the guest loads the host's chapter by itself.
- A version mismatch is shown in the lobby; no auto-update.
- Unit tests and a network simulation test.
- Fixed pose sequence reset when a partner restarts before timeout, 8 m spawner abandon threshold (Jackson dam), chapter reload node/unload checks in `FinishJoin`, and pending retry queue for not-yet-spawned enemies.
- Added `BorrowLivingPerson` fallback, hero-look fallback when partner look is missing/refused, `npc-aim-at-point` pitch sync, host-to-guest companion/enemy position sync, shared carryable planks/ladders & doors (`objects`), throws, medkit healing gesture, and host difficulty sync.
- Not in this version: animation sync.
