#include "game/world.hpp"

#include <cstddef>

#include "game/engine.hpp"
#include "game/hero.hpp"

using namespace engine;

namespace world {

namespace {

constexpr uintptr_t kLevelMgrRva = 0x6433130;  // the manager get-spawner walks
constexpr uintptr_t kMgrLevels = 0x1E0, kMgrLevelCount = 0x1D8, kLevelSpawnData = 0x100;

// Spawner head in one read (layout as in Part II, confirmed in Part I by tlou-together 0.x).
struct SpawnerHead {
	float pos[4], rot[4];
	uint8_t pad0[0x18];
	uint64_t sid;      // +0x38 name of what it makes
	uint8_t pad1[0x10];
	uintptr_t name;    // +0x50
	uint8_t pad2[0x18];
	uint64_t type;     // +0x70, 0 = player start
	uintptr_t art;     // +0x78
	uint8_t flags0, flags1;
};
static_assert(offsetof(SpawnerHead, sid) == 0x38 && offsetof(SpawnerHead, name) == 0x50 && offsetof(SpawnerHead, type) == 0x70 &&
	offsetof(SpawnerHead, art) == 0x78 && offsetof(SpawnerHead, flags0) == 0x80);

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
			if (!fn(h)) return;
		}
	}
}

}  // namespace

std::string PlayerLook(const float around[3]) {
	std::string art;
	if (const uint64_t group = Call(g_dc.artGroup, { Sid("player") }))
		ForEach([&](const SpawnerHead& h) {
			std::string a = ReadName(h.art);
			if (a.empty() || Sid(a.c_str()) != group) return true;
			art = std::move(a);
			return false;
		});
	if (!art.empty()) return art;
	float best = 1e30f;  // nearest player start
	ForEach([&](const SpawnerHead& h) {
		if (h.type) return true;
		const float dx = h.pos[0] - around[0], dy = h.pos[1] - around[1], dz = h.pos[2] - around[2];
		const float d = dx * dx + dy * dy + dz * dz;
		if (d >= best || ReadName(h.name).find("-player-") == std::string::npos) return true;
		if (std::string a = ReadName(h.art); !hero::FromArt(a).empty()) {
			best = d;
			art = std::move(a);
		}
		return true;
	});
	return art;
}

}  // namespace world
