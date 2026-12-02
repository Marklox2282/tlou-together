#pragma once
// Rules for picking an NPC spawner to make the partner's copy from. Pure string logic (unit tested).
// Lessons from tlou-together 0.x, each one cost a broken test session:
//  - story character spawners ("t1x-tess-costume-01") make another REAL Tess, not a copy: clones
//    filled the buddy list and saving a checkpoint asserted (m_buddyCount <= kMaxNumBuddiesAtOnce);
//  - "t1x-" art also exists on items (t1x-tool-clump-cleaning-rod): spawning it crashed the game;
//  - cutscene spawners (igc-, movie-, continue-) and posed NPCs (sleeping, sitting, corpses) ignore
//    move commands - the copy just hangs there;
//  - infected and dogs: no; the partner's look on a skeleton of the other sex T-poses.
#include <string>

namespace looks {

inline bool Has(const std::string& s, const char* w) { return s.find(w) != std::string::npos; }
inline bool Starts(const std::string& s, const char* w) { return s.rfind(w, 0) == 0; }

// "t1x-joel-costume-01" -> "joel"; not a story character -> "".
inline std::string HeroName(const std::string& art) {
	if (!Starts(art, "t1x-") || !Has(art, "-costume")) return {};
	const size_t end = art.find('-', 4);
	return art.substr(4, end == std::string::npos ? std::string::npos : end - 4);
}

inline bool IsFemaleHero(const std::string& name) {
	for (const char* f : { "ellie", "sarah", "tess", "marlene", "riley", "maria" })
		if (name == f) return true;
	return false;
}

// Is the art's skeleton the same sex as hero's ("" = unknown: any).
inline bool SameSex(const std::string& art, const std::string& hero) {
	if (hero.empty()) return true;
	const bool female = IsFemaleHero(hero);
	if (const std::string name = HeroName(art); !name.empty()) return IsFemaleHero(name) == female;
	return Has(art, female ? "-f-" : "-m-");
}

inline bool IsInfectedArt(const std::string& art) {
	for (const char* w : { "infected", "clicker", "runner", "stalker", "bloater", "shambler", "dog", "horse" })
		if (Has(art, w)) return true;
	return false;
}

inline bool IsHostileArt(const std::string& art) {
	for (const char* w : { "marauder", "hunter", "cannibal", "military", "fedra", "firefly", "bandit", "infected" })
		if (Has(art, w)) return true;
	return false;
}

// Ordinary human NPC art (survivor-m-02, smuggler-f-01, military-m-03...).
inline bool IsPersonArt(const std::string& art) {
	if (art.empty() || IsInfectedArt(art) || !HeroName(art).empty() || Starts(art, "t1x-")) return false;
	return Starts(art, "survivor-") || Starts(art, "smuggler-") || Starts(art, "military-") || Has(art, "-m-") || Has(art, "-f-");
}

inline bool IsCutsceneSpawner(const std::string& name) {
	return Starts(name, "continue-") || Starts(name, "igc-") || Starts(name, "movie-") || Has(name, "-igc-") ||
		Has(name, "-movie-") || Has(name, "-continue-") || (name.size() >= 4 && name.compare(name.size() - 4, 4, "-igc") == 0);
}

inline bool IsPosedSpawner(const std::string& name) {
	for (const char* w : { "sleep", "sitting", "-sit-", "injured", "wounded", "corpse", "dead", "-bed", "lying", "-lay-" })
		if (Has(name, w)) return true;
	return false;
}

// 0: never use. Higher is better. name: spawner name, art: its look, hero: whom the copy shows.
inline int SpawnerScore(const std::string& name, const std::string& art, const std::string& hero) {
	if (!IsPersonArt(art) || IsCutsceneSpawner(name) || IsPosedSpawner(name)) return 0;
	const bool npc = Starts(name, "npc-") || Has(name, "-npc-");
	const bool simple = Starts(name, "snpc-") || Has(name, "-snpc-");  // simplified crowd NPC
	if (!npc && !simple && !Starts(art, "survivor-") && !Starts(art, "smuggler-") && !Starts(art, "military-"))
		return 0;  // "-f-" in "window-blinds-a-single-f-wind" is not a woman
	// Ambient civilians (npc-civ-sweeper in the Boston QZ) are driven by the level's own scripts: the copy
	// walked on its own and was pulled back 77 m. Only if nothing else is there.
	if (Has(name, "-civ-") || Starts(name, "civ-")) return 1;
	return (SameSex(art, hero) ? 8 : 4) + (npc ? 3 : simple ? 0 : 1);
}

// A look sent by the partner may be cut by the old 23-char field; we send 47 chars now, but keep
// the check: a cut name is a prefix of a real art name.
inline bool SameLook(const std::string& full, const std::string& sent) {
	return full == sent || (sent.size() >= 23 && full.size() > sent.size() && full.compare(0, sent.size(), sent) == 0);
}

}  // namespace looks
