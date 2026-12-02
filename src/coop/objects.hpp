#pragma once
// Shared carryable planks/ladders and doors: when one player places a plank/ladder or opens a
// door, the same object/door updates in the partner's world. Script thread + Door::OnEvent hook.
#include <cstdint>

#include "coop/state.hpp"
#include "game/engine.hpp"

namespace objects {

bool Init();  // installs the Door::OnEvent hook
void Tick(bool connected, const coop::MeView& me, uint64_t nowMs);
void Reset();       // new connection / reload: clear caches
void ResendDoors(); // both reached the same chapter: send already-opened doors

}  // namespace objects
