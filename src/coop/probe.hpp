#pragma once
// F9 experiment: make the partner's figure with spawn-object, without any NPC spawner (for levels
// where the copy has nothing to be made from). One press tries every way of calling it and logs
// the result; a figure that appears is moved to the partner (no animation yet). Script thread.
#include <cstdint>

#include "coop/state.hpp"

namespace probe {

void Request();  // any thread (F9)
bool Active();   // script thread: the figure is there (it is the partner; no NPC copy then)
void Tick(const coop::PartnerView& p, const coop::MeView& me, uint64_t nowMs);

}  // namespace probe
