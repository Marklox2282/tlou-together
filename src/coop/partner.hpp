#pragma once
// The partner in the own world: an NPC copy with its AI off, driven by the partner's poses.
// Script thread only.
#include <cstdint>

#include "config.hpp"
#include "coop/state.hpp"

namespace partner {

void Tick(const Config& cfg, const coop::PartnerView& p, const coop::MeView& me, uint64_t nowMs);
uint64_t Current();               // the copy's name (0: none)
uint64_t LastCopyShotMs();
void TogglePuppet();              // F11 (any thread): puppet mode on/off over the ini value        // when the copy last fired (its bullets are only for show)

}  // namespace partner
