#include "game/spawners.hpp"

#include <algorithm>
#include <cstddef>

#include "game/engine.hpp"
#include "game/looks.hpp"
#include "log.hpp"

using namespace engine;

namespace spawners {

namespace {

constexpr uintptr_t kLevelMgrRva = 0x6433130;  // the manager get-spawner walks
constexpr uintptr_t kMgrLevels = 0x1E0, kMgrLevelCount = 0x1D8, kLevelSpawnData = 0x100;
constexpr uint8_t kSpDisabled = 0x08, kSpMultiSpawn = 0x10;

// Spawner head in one read (layout as in Part II).
struct SpawnerHead {
	float pos[4], rot[4];
	uint8_t pad0[0x18];
	uint64_t sid;      // +0x38 name of the NPC it makes
	uint8_t pad1[0x10];
	uintptr_t name;    // +0x50
	uint8_t pad2[0x18];
	uint64_t type;     // +0x70, 0 = player start
	uintptr_t art;     // +0x78
	uint8_t flags0, flags1;
};
static_assert(offsetof(SpawnerHead, sid) == 0x38 && offsetof(SpawnerHead, name) == 0x50 && offsetof(SpawnerHead, type) == 0x70 &&
	offsetof(SpawnerHead, art) == 0x78 && offsetof(SpawnerHead, flags0) == 0x80 && offsetof(SpawnerHead, flags1) == 0x81);

// All spawners of the loaded levels; fn returns false to stop.
template <typename Fn>
void ForEach(Fn&& fn) {
	constexpr uint32_t kMaxLevels = 0x200;
	constexpr int32_t kMaxPerLevel = 20000;
	static uintptr_t levelPtrs[kMaxLevels], list[kMaxPerLevel];  // script context: one thread at a time
	const uintptr_t mgr = ReadPtr(g_base + kLevelMgrRva), levels = mgr ? ReadPtr(mgr + kMgrLevels) : 0;
	uint32_t count = 0;
	if (!levels || !Read(mgr + kMgrLevelCount, count) || count > kMaxLevels || !SafeCopy(levelPtrs, levels, count * 8ull)) return;
	for (uint32_t i = 0; i < count; ++i) {
		const uintptr_t sd = ReadPtr(levelPtrs[i] + kLevelSpawnData), arr = sd ? ReadPtr(sd + 8) : 0;
		int32_t n = 0;
		if (!arr || !Read(sd + 0x10, n) || n <= 0 || n > kMaxPerLevel || !SafeCopy(list, arr, n * 8ull)) continue;
		for (int32_t j = 0, misses = 0; j < n && misses < 8; ++j) {  // a garbage level must not cost thousands of reads
			SpawnerHead h{};
			if (!list[j] || !Read(list[j], h)) {
				++misses;
				continue;
			}
			misses = 0;
			if (!fn(list[j], h)) return;
		}
	}
}

}  // namespace

std::vector<Candidate> FindCopyCandidates(const std::string& hero, const std::vector<uintptr_t>& exclude, bool liveOnly) {
	std::vector<Candidate> out;
	ForEach([&](uintptr_t sp, const SpawnerHead& h) {
		if (!h.type || !h.sid || (h.flags0 & kSpDisabled)) return true;
		if (std::find(exclude.begin(), exclude.end(), sp) != exclude.end()) return true;
		const std::string art = ReadName(h.art);
		if (!looks::IsPersonArt(art)) return true;  // cheap filter before reading the name
		const std::string name = ReadName(h.name);
		const int score = looks::SpawnerScore(name, art, hero);
		if (!score) return true;
		// Normal mode: a spawner whose NPC already lives would hand back that NPC. liveOnly: the opposite,
		// a living NPC means this part of the location is active (Jackson: free spawners there were dead).
		const bool alive = (Call(g_dc.entityExists, { h.sid }) & 1) != 0;
		if (alive != liveOnly) return true;
		out.push_back({ sp, h.sid, name, art, score });
		return out.size() < 256;
	});
	std::stable_sort(out.begin(), out.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
	return out;
}

uint64_t SpawnCopy(const Candidate& c, const std::vector<std::string>& looks, const float pos[3], const float rot[4]) {
	uint8_t f1 = 0;
	uint64_t sid = 0;
	if (!Read(c.spawner + 0x38, sid) || sid != c.sid || !Read(c.spawner + 0x81, f1)) return 0;  // level unloaded since
	const uint64_t frame = BoundFrame(pos, rot);
	if (!frame) return 0;
	// Multi-spawn for the call: otherwise the spawner refuses to make a second NPC.
	auto* flags1 = reinterpret_cast<uint8_t*>(c.spawner + 0x81);
	*flags1 = static_cast<uint8_t>(f1 | kSpMultiSpawn);
	uint64_t npc = 0;
	for (const std::string& look : looks) {
		if (look.empty()) continue;
		npc = Call(g_dc.spawnWithLook, { c.sid, frame, Sid(look.c_str()) });
		if (npc && npc != c.sid) break;
		Log("spawn: look %s refused, trying fallback", look.c_str());
		npc = 0;
	}
	if (!npc) npc = Call(g_dc.spawnWithLook, { c.sid, frame, 0 });
	*flags1 = f1;
	return npc && npc != c.sid ? npc : 0;
}

std::string ArtOfHero(const std::string& hero) {
	std::string art;
	if (hero.empty()) return art;
	ForEach([&](uintptr_t, const SpawnerHead& h) {
		std::string a = ReadName(h.art);
		if (looks::HeroName(a) != hero) return true;
		art = std::move(a);
		return false;
	});
	return art;
}

std::string ArtWithPrefix(const std::string& prefix) {
	std::string art;
	if (prefix.empty()) return art;
	ForEach([&](uintptr_t, const SpawnerHead& h) {
		std::string a = ReadName(h.art);
		if (a.size() <= prefix.size() || a.compare(0, prefix.size(), prefix) != 0) return true;
		art = std::move(a);
		return false;
	});
	return art;
}

std::string PlayerLook(const float around[3]) {
	std::string art;
	if (const uint64_t group = Call(g_dc.artGroup, { Sid("player") }))
		ForEach([&](uintptr_t, const SpawnerHead& h) {
			std::string a = ReadName(h.art);
			if (a.empty() || Sid(a.c_str()) != group) return true;
			art = std::move(a);
			return false;
		});
	if (!art.empty()) return art;
	float best = 1e30f;  // nearest player start ("-player-" spawner, type 0)
	ForEach([&](uintptr_t, const SpawnerHead& h) {
		if (h.type) return true;
		const float dx = h.pos[0] - around[0], dy = h.pos[1] - around[1], dz = h.pos[2] - around[2];
		const float d = dx * dx + dy * dy + dz * dz;
		if (d >= best || ReadName(h.name).find("-player-") == std::string::npos) return true;
		if (std::string a = ReadName(h.art); !looks::HeroName(a).empty()) {
			best = d;
			art = std::move(a);
		}
		return true;
	});
	if (!art.empty()) return art;
	ForEach([&](uintptr_t, const SpawnerHead& h) {
		if (!h.type) return true;
		std::string a = ReadName(h.art);
		if (looks::HeroName(a).empty()) return true;
		art = std::move(a);
		return false;
	});
	return art;
}

uint64_t BorrowLivingPerson(const float around[3], float maxDist, const std::string& hero, const std::vector<uint64_t>& exclude,
	std::string& nameOut) {
	uint64_t best = 0;
	bool bestSame = false;
	float bestD = maxDist * maxDist;
	ForEach([&](uintptr_t, const SpawnerHead& h) {
		if (!h.type || !h.sid) return true;
		if (std::find(exclude.begin(), exclude.end(), h.sid) != exclude.end()) return true;
		const std::string art = ReadName(h.art);
		if (!looks::IsPersonArt(art) || looks::IsHostileArt(art)) return true;
		const std::string name = ReadName(h.name);
		if (looks::IsCutsceneSpawner(name) || looks::IsPosedSpawner(name)) return true;
		if (!(Call(g_dc.entityExists, { h.sid }) & 1)) return true;
		Locator l{};
		if (!NpcLocator(h.sid, l)) return true;
		const float dx = l.pos[0] - around[0], dy = l.pos[1] - around[1], dz = l.pos[2] - around[2];
		const bool same = hero.empty() || looks::SameSex(art, hero);
		if (const float d = dx * dx + dy * dy + dz * dz; (same && !bestSame) || (same == bestSame && d < bestD)) {
			bestD = d;
			bestSame = same;
			best = h.sid;
			nameOut = name + " (" + art + ")";
		}
		return true;
	});
	return best;
}

std::vector<uint64_t> CarryableSids(std::vector<std::string>& names) {
	std::vector<uint64_t> out;
	names.clear();
	ForEach([&](uintptr_t, const SpawnerHead& h) {
		if (!h.type || !h.sid) return true;
		const std::string name = ReadName(h.name), art = ReadName(h.art);
		if (looks::Has(name, "npc") || looks::Has(art, "costume")) return true;
		if (looks::Has(name, "plank") || looks::Has(art, "plank") || looks::Has(name, "ladder") || looks::Has(art, "ladder")) {
			out.push_back(h.sid);
			names.push_back(name + " (" + art + ")");
		}
		return out.size() < 64;
	});
	return out;
}

}  // namespace spawners
