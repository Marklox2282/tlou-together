#pragma once
// Animation mirror: the figure plays exactly the animation list the game builds for the own player.
// Method from Twelve Weeks / TLOU2-Coop (GPL-3.0): hook AnimControl::CreateAnimCmds, copy the
// player's command list, write it into the figure's list instead of its own. The figure must have
// the player's skeleton (the F9 figure has the very same one). Same game process only for now: the
// list carries pointers to this game's clips.
#include <cstdint>

namespace mirror {

bool Init();  // installs the hook (boot)
// Script thread, every tick: the figure to animate (0 = none). Finds its object, checks its skeleton.
void SetFigure(uint64_t figureSid, uint64_t nowMs);
void LogStats(uint64_t nowMs);  // once in a while: lists captured / replayed / refused

}  // namespace mirror
