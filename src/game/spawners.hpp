#pragma once
// The levels' spawners: making the partner's copy, and finding the player's own look (art name).
#include <cstdint>
#include <string>
#include <vector>

namespace spawners {

struct Candidate {
	uintptr_t spawner = 0;
	uint64_t sid = 0;
	std::string name, art;
	int score = 0;
};

// Spawners an NPC copy can be made from, best first; `exclude`: spawners that failed already.
// liveOnly: only spawners whose own NPC is alive now (that part of the location is active).
// Walks every spawner: call rarely (once per checkpoint, then use the list). Script context.
std::vector<Candidate> FindCopyCandidates(const std::string& hero, const std::vector<uintptr_t>& exclude, bool liveOnly);

// Spawn a copy from c at pos/rot trying `looks` in order (empty: the spawner's own). 0 on failure. Script context.
uint64_t SpawnCopy(const Candidate& c, const std::vector<std::string>& looks, const float pos[3], const float rot[4]);

// First loaded "-costume" art for `hero` (e.g. "joel" -> "t1x-joel-costume-01"). Script context.
std::string ArtOfHero(const std::string& hero);

// The player's own look ("t1x-joel-costume-02-no-backpack"): the player's art group matched against
// spawner arts; unknown -> the art of the nearest player start. Script context, walks spawners.
std::string PlayerLook(const float around[3]);

// A full art name starting with `prefix` (completes a cut look). Script context.
std::string ArtWithPrefix(const std::string& prefix);

// Nearest living ordinary non-hostile resident within `maxDist` m (fallback when spawners stay inactive).
uint64_t BorrowLivingPerson(const float around[3], float maxDist, const std::string& hero, const std::vector<uint64_t>& exclude,
	std::string& nameOut);

// Carryable planks and ladders in the loaded levels (for syncing placements). Script context.
std::vector<uint64_t> CarryableSids(std::vector<std::string>& names);

}  // namespace spawners
