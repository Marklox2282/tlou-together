#pragma once
// F9 experiment: make the partner's figure with spawn-object, without any NPC spawner (for levels
// where the copy has nothing to be made from). Each press tries the next way of calling it and logs
// the result; a figure that appears is moved to the partner (no animation yet). Script thread.
#include <cstdint>

#include "coop/state.hpp"

namespace probe {

void Request();  // any thread (F9)
void Tick(const coop::PartnerView& p, const coop::MeView& me, uint64_t nowMs);

}  // namespace probe
