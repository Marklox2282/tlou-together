#pragma once
// Shared enemies: an enemy hurt or killed in one game is hurt or killed in the other. Each game
// still runs its own enemy AI. Script thread only.
#include <cstdint>

namespace enemies {

void Tick(bool connected, bool host, bool cutscene, uint64_t copy, uint64_t ownShotMs, uint64_t copyShotMs, uint64_t nowMs);
void Reset();       // new connection / level reload: forget everything
void ResendDead();  // both are in the same checkpoint now: tell the partner who is already dead

}  // namespace enemies
