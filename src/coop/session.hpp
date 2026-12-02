#pragma once
// The mod's two per-frame entry points.
#include <cstdint>

namespace session {

void Init();                       // after the hooks: config, menu
void FrameTick(uint64_t nowMs);    // main thread, end of frame: keys, network, notes
void ScriptTick(uint64_t nowMs);   // script context, once per frame: the own player, the copy, enemies

}  // namespace session
