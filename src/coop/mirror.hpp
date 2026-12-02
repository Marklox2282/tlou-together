#pragma once
// Animation mirror: the figure plays exactly the animation list the game builds for the own player.
// Method from Twelve Weeks / TLOU2-Coop (GPL-3.0): hook AnimControl::CreateAnimCmds, copy the
// player's command list, write it into the figure's list instead of its own. The figure must have
// the player's skeleton (the F9 figure has the very same one). The partner's list names its clips;
// they are looked up in this game when played.
#include <cstdint>
#include <vector>

namespace mirror {

bool Init();  // installs the hook (boot)
// Script thread, every tick: the figure to animate (0 = none) and whether the own list is wanted
// (connected: it is sent). Finds the figure's object, checks its skeleton.
void SetFigure(uint64_t figureSid, bool capture, uint64_t nowMs);
// Frame thread: the own newest list in wire form (false: nothing new); the list to play on the figure
// (the partner's, or the own one in a solo test). Lists that fail net::AnimWireValid are dropped.
bool TakeOwn(std::vector<uint32_t>& out);
void SetRemote(const std::vector<uint32_t>& list);
void LogStats(uint64_t nowMs);  // every 5 s while anything happens

}  // namespace mirror
