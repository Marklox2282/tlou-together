#pragma once
// The co-op session: network link, lobby menu, keys, notes, exchanging where each player is.
#include <cstdint>
#include <string>
#include "sync4.hpp"

#include "game/engine.hpp"

namespace session {

// What the own game is doing, written by the script thread (game/watch) and read by the frame thread.
struct Me {
	bool inLevel = false, cutscene = false;
	engine::Chapter chapter;
	sync4::Point point{};
    sync4::Quat rotation{};
	bool located{};
    uint64_t sampled{};
	std::string hero;  // "joel", "ellie", "sarah"; "" unknown
};
void SetMe(const Me& me);

void Init();                     // after the hooks: the menu item
void FrameTick(uint64_t nowMs);  // main thread, end of frame: keys, network, notes
void MenuTick();                 // every script call (cheap): the menu's notes and window, main thread only

}  // namespace session
