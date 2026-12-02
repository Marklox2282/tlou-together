#pragma once
// The own player and the story: reads what the partner needs to see (MeView), notices the own death,
// and does the requests: F7 teleport to the partner, F5 / auto load of the partner's chapter, reload
// of the own checkpoint (shared death). Script thread only.
#include <cstdint>

#include "config.hpp"
#include "coop/state.hpp"

namespace story {

// Reads the own player into `me` (also stored with coop::SetMe) and does the pending requests.
void Tick(const Config& cfg, const coop::PartnerView& partner, coop::MeView& me, uint64_t nowMs);
uint64_t LastOwnShotMs();   // when the own player last fired
bool Loading();             // a chapter load started by the mod is not finished yet

}  // namespace story
