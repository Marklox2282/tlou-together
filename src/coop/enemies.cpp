#include "coop/enemies.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

#include "coop/state.hpp"
#include "game/engine.hpp"
#include "log.hpp"

using namespace engine;

namespace enemies {

namespace {

constexpr uint64_t kScanMs = 100, kPosMs = 200, kSnapEveryMs = 3000, kShotWindowMs = 400, kPendingTtlMs = 10000;
constexpr int kMaxEnemies = 256, kMaxBuddies = 8;
constexpr size_t kMaxPosSent = 24;
constexpr float kSnapDist = 6.0f;

// What we knew of each enemy: only real changes are sent, and what came from the partner is not
// sent back as our own.
struct Known {
	float health;
	bool dead;
};
struct Pending {
	coop::EnemyEvent e;
	uint64_t until;
};
struct RemoteNpc {
	coop::Loc loc;
	uint64_t at = 0, snappedAt = 0;
};
std::unordered_map<uint64_t, Known> g_known;
std::unordered_map<uint64_t, RemoteNpc> g_remote;
std::vector<Pending> g_pending;
uint64_t g_lastScan = 0, g_lastPos = 0;
bool g_resendDead = false;

float Health(uint64_t npc) { return AsFloat(Call(g_dc.getHealth, { npc })); }
bool Dead(uint64_t npc) { return Call(g_dc.isDead, { npc }) & 1; }
bool Exists(uint64_t npc) { return Call(g_dc.entityExists, { npc }) & 1; }

void QueuePending(const coop::EnemyEvent& e, uint64_t now) {
	for (Pending& p : g_pending) {
		if (p.e.npc != e.npc) continue;
		p.e.dead = p.e.dead || e.dead;
		if (!p.e.dead && std::isfinite(e.health)) p.e.health = (std::min)(p.e.health, e.health);
		p.until = now + kPendingTtlMs;
		return;
	}
	if (g_pending.size() < 128) g_pending.push_back({ e, now + kPendingTtlMs });
}

bool ApplyNow(const coop::EnemyEvent& e, uint64_t copy) {
	if (!e.npc || e.npc == copy) return true;
	if (!Exists(e.npc)) return false;
	Known& k = g_known.try_emplace(e.npc, Known{ Health(e.npc), false }).first->second;
	if (Dead(e.npc)) {
		k.dead = true;
		return true;
	}
	if (e.dead) {
		k = { 0.0f, true };  // remember first: our own scan must not send it back
		Call(g_dc.npcDie, { e.npc, 0, 0, 0, 0 });
		if (!Dead(e.npc)) Call(g_dc.setHealth, { e.npc, F(0.0f) });
		Log("enemies: partner killed %016llX", static_cast<unsigned long long>(e.npc));
		return true;
	}
	const float local = Health(e.npc);
	if (std::isfinite(e.health) && e.health >= 0.0f && e.health < local - 0.01f) {
		Call(g_dc.setHealth, { e.npc, F(e.health) });
		Log("enemies: partner hit %016llX: %.1f -> %.1f", static_cast<unsigned long long>(e.npc), local, e.health);
		k.health = e.health;
	} else {
		k.health = (std::min)(k.health, local);
	}
	return true;
}

void Apply(const coop::EnemyEvent& e, uint64_t copy, uint64_t now) {
	if (!ApplyNow(e, copy)) QueuePending(e, now);
}

void Scan(uint64_t copy, uint64_t ownShotMs, uint64_t copyShotMs, uint64_t now) {
	uint64_t list[kMaxEnemies];
	const int n = DarrayNames("all-enemy-npcs", list, kMaxEnemies);
	std::vector<uint64_t> seen(list, list + n);
	// The copy's bullet (not ours) hurt an enemy: the partner sends that damage himself - undo it here.
	const bool copyShot = now - copyShotMs < kShotWindowMs && now - ownShotMs >= kShotWindowMs;
	for (uint64_t npc : seen) {
		if (npc == copy || !Exists(npc)) continue;
		const float h = Health(npc);
		const bool dead = Dead(npc);
		auto it = g_known.find(npc);
		if (it == g_known.end()) {
			g_known[npc] = { h, dead };
			continue;
		}
		Known& k = it->second;
		const bool newlyDead = dead && !k.dead;
		const bool hurt = !dead && std::isfinite(h) && h < k.health - 0.01f;
		if (hurt && copyShot) {
			Call(g_dc.setHealth, { npc, F(k.health) });
			continue;
		}
		if (newlyDead || hurt) {
			coop::PushEnemyOut({ npc, dead ? 0.0f : h, dead });
			Log("enemies: my %s %016llX: %.1f -> %.1f", newlyDead ? "kill" : "hit", static_cast<unsigned long long>(npc), k.health, h);
		}
		k = { h, dead };
	}
	// A killed enemy leaves the list at once, rarely seen dead there: check everyone who was alive
	// and disappeared. Not there at all: removed by a script, not a kill.
	std::sort(seen.begin(), seen.end());
	for (auto it = g_known.begin(); it != g_known.end();) {
		const uint64_t npc = it->first;
		Known& k = it->second;
		if (k.dead || std::binary_search(seen.begin(), seen.end(), npc)) {
			++it;
			continue;
		}
		if (!Exists(npc)) {
			it = g_known.erase(it);
			continue;
		}
		if (Dead(npc) || Health(npc) <= 0.0f) {
			coop::PushEnemyOut({ npc, 0.0f, true });
			Log("enemies: my kill %016llX (left the list dead)", static_cast<unsigned long long>(npc));
			k = { 0.0f, true };
		}
		++it;
	}
}

void SendPositions(uint64_t copy) {
	Locator me{};
	if (!PlayerLocator(me)) return;
	auto dist2 = [](const float a[3], const float b[3]) {
		const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
		return dx * dx + dy * dy + dz * dz;
	};
	std::vector<std::pair<float, coop::NpcPosEvent>> list;
	uint64_t buddies[kMaxBuddies];
	const int nb = DarrayNames("all-buddy-npcs", buddies, kMaxBuddies);
	for (int i = 0; i < nb; ++i) {
		const uint64_t npc = buddies[i];
		Locator l{};
		if (npc == copy || !NpcLocator(npc, l) || Dead(npc)) continue;
		coop::NpcPosEvent e{ npc, {} };
		for (int k = 0; k < 3; ++k) e.loc.pos[k] = l.pos[k];
		for (int k = 0; k < 4; ++k) e.loc.rot[k] = l.rot[k];
		list.push_back({ -1.0f, e });
	}
	uint64_t enemies[kMaxEnemies];
	const int ne = DarrayNames("all-enemy-npcs", enemies, kMaxEnemies);
	for (int i = 0; i < ne; ++i) {
		const uint64_t npc = enemies[i];
		Locator l{};
		if (npc == copy || !NpcLocator(npc, l) || Dead(npc)) continue;
		coop::NpcPosEvent e{ npc, {} };
		for (int k = 0; k < 3; ++k) e.loc.pos[k] = l.pos[k];
		for (int k = 0; k < 4; ++k) e.loc.rot[k] = l.rot[k];
		list.push_back({ dist2(l.pos, me.pos), e });
	}
	std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
	for (size_t i = 0; i < list.size() && i < kMaxPosSent; ++i) coop::PushNpcPosOut(list[i].second);
}

void CorrectPositions(uint64_t copy, uint64_t now) {
	for (const coop::NpcPosEvent& e : coop::TakeNpcPosIn()) {
		if (!e.npc) continue;
		RemoteNpc& r = g_remote[e.npc];
		r.loc = e.loc;
		r.at = now;
	}
	CameraView view{};
	bool viewRead = false;
	for (auto it = g_remote.begin(); it != g_remote.end();) {
		if (now - it->second.at > 2000) {
			it = g_remote.erase(it);
			continue;
		}
		const uint64_t npc = it->first;
		RemoteNpc& r = it->second;
		++it;
		if (now - r.snappedAt < kSnapEveryMs || npc == copy || !Exists(npc) || Dead(npc)) continue;
		Locator cur{};
		if (!NpcLocator(npc, cur) || coop::Dist(cur.pos, r.loc.pos) < kSnapDist) continue;
		if (!viewRead) {
			view = CurrentView();
			viewRead = true;
		}
		if (Seen(view, cur.pos) || Seen(view, r.loc.pos)) continue;
		PlaceNpc(npc, r.loc.pos, r.loc.rot);
		r.snappedAt = now;
		Log("enemies: moved %016llX to the host's position (%.1f m off)",
			static_cast<unsigned long long>(npc), coop::Dist(cur.pos, r.loc.pos));
	}
}

}  // namespace

void Reset() {
	g_known.clear();
	g_remote.clear();
	g_pending.clear();
}
void ResendDead() { g_resendDead = true; }

void Tick(bool connected, bool host, bool cutscene, uint64_t copy, uint64_t ownShotMs, uint64_t copyShotMs, uint64_t now) {
	if (!connected) return;
	if (g_resendDead) {
		g_resendDead = false;
		int n = 0;
		for (const auto& [npc, k] : g_known)
			if (k.dead && npc != copy) {
				coop::PushEnemyOut({ npc, 0.0f, true });
				++n;
			}
		if (n) Log("enemies: told the partner about %d dead enemies", n);
	}
	for (const coop::EnemyEvent& e : coop::TakeEnemyIn()) Apply(e, copy, now);
	if (!g_pending.empty()) {
		std::vector<Pending> keep;
		for (const Pending& p : g_pending)
			if (!ApplyNow(p.e, copy) && now < p.until) keep.push_back(p);
		g_pending = std::move(keep);
	}
	if (now - g_lastPos >= kPosMs) {
		g_lastPos = now;
		if (host) SendPositions(copy);
		else if (!cutscene) CorrectPositions(copy, now);
		else coop::TakeNpcPosIn();  // drain while in cutscene
	}
	if (now - g_lastScan < kScanMs) return;
	g_lastScan = now;
	Scan(copy, ownShotMs, copyShotMs, now);
}

}  // namespace enemies
