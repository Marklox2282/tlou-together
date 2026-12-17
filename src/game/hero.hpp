#pragma once
// Who the player is. Rule of this mod: both players are always the chapter's hero (host Joel ->
// guest Joel; Sarah in the prologue, Ellie in her chapters). The partner is drawn with the same hero
// skeleton, so the hero's animations are always loaded on both sides (the old NPC copies on another
// skeleton could not play them: A-pose). Pure string logic, unit tested.
#include <string>

namespace hero {

// "t1x-joel-costume-02-no-backpack" -> "joel"; not a story character's costume -> "".
inline std::string FromArt(const std::string& art) {
	if (art.rfind("t1x-", 0) != 0 || art.find("-costume") == std::string::npos) return {};
	const size_t end = art.find('-', 4);
	return art.substr(4, end == std::string::npos ? std::string::npos : end - 4);
}

// Heroes the player can be in Part I and Left Behind.
inline bool IsPlayable(const std::string& name) { return name == "joel" || name == "ellie" || name == "sarah"; }

}  // namespace hero
