#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <safetyhook.hpp>

#include "coop/objects.hpp"
#include "coop/trail.hpp"
#include "game/engine.hpp"
#include "game/spawners.hpp"
#include "log.hpp"

using namespace engine;

namespace objects {

namespace {

constexpr uint64_t kTickMs = 250;
constexpr float kMovedM = 0.4f, kStillM = 0.05f, kDoorMaxDistM = 5.0f;
constexpr uintptr_t kDoorOnEventRva = 0x128ED74;  // Door::OnEvent (AnalogDoor vtable+0x70, build 685BEBE1)
constexpr uintptr_t kDoorProcessOffset = 0xD8;    // *(door + 0xD8) -> ProcessInfo, +0x10 = uint64_t sid
constexpr uint64_t kDoorCandidateTtlMs = 2000, kDoorEchoSuppressMs = 4000;
constexpr uint64_t kDoorSentCooldownMs = 2500, kDoorRetryWaitMs = 4000;

struct Known {
	float sent[3]{};
	float last[3]{};
	bool seen = false;
};

struct DoorCandidate {
	uint64_t sid, eventSid;
	uint64_t at;
};

struct PendingDoor {
	uint64_t sid;
	uint64_t until;
};

SRWLOCK g_doorLock = SRWLOCK_INIT;
std::vector<DoorCandidate> g_doorEvents;
std::unordered_map<uint64_t, uint64_t> g_remoteDoors;
safetyhook::InlineHook g_doorHook;

std::vector<uint64_t> g_sids;
std::unordered_map<uint64_t, Known> g_known;
std::unordered_map<uint64_t, uint64_t> g_sentDoors;
std::vector<PendingDoor> g_pendingDoorsIn;
std::vector<uint64_t> g_openedChapterDoors;
Chapter g_scannedFor;
uint64_t g_lastTick = 0, g_rescanAt = 0;
int g_rescansLeft = 0;
bool g_reset = false, g_resendDoors = false;

bool IsPlayerDoorEvent(uint64_t ev) {
	return ev == Sid("on-door-open") || ev == Sid("open-door") || ev == Sid("break-door") || ev == Sid("set-door-open");
}

void PruneDoorMap(std::unordered_map<uint64_t, uint64_t>& m, uint64_t now, uint64_t ttl) {
	for (auto it = m.begin(); it != m.end();)
		it = (now - it->second > ttl) ? m.erase(it) : std::next(it);
}

bool RecentRemoteDoorLocked(uint64_t sid, uint64_t now) {
	const auto it = g_remoteDoors.find(sid);
	return it != g_remoteDoors.end() && now - it->second <= kDoorEchoSuppressMs;
}

uintptr_t __fastcall Hook_DoorOnEvent(uintptr_t door, uintptr_t eventData, uintptr_t a3, uintptr_t a4) {
	uint64_t eventSid = 0;
	if (door && eventData && Read(eventData, eventSid) && IsPlayerDoorEvent(eventSid)) {
		const uintptr_t proc = ReadPtr(door + kDoorProcessOffset);
		uint64_t doorSid = 0;
		if (proc && Read(proc + 0x10, doorSid) && doorSid) {
			const uint64_t now = GetTickCount64();
			AcquireSRWLockExclusive(&g_doorLock);
			PruneDoorMap(g_remoteDoors, now, kDoorEchoSuppressMs);
			if (!RecentRemoteDoorLocked(doorSid, now) && g_doorEvents.size() < 32) {
				const bool dup = !g_doorEvents.empty() && g_doorEvents.back().sid == doorSid &&
					g_doorEvents.back().eventSid == eventSid && now - g_doorEvents.back().at < 500;
				if (!dup) g_doorEvents.push_back({ doorSid, eventSid, now });
			}
			ReleaseSRWLockExclusive(&g_doorLock);
		}
	}
	return g_doorHook.call<uintptr_t>(door, eventData, a3, a4);
}

bool HasOpenedDoor(uint64_t sid) {
	return std::find(g_openedChapterDoors.begin(), g_openedChapterDoors.end(), sid) != g_openedChapterDoors.end();
}

void RememberDoor(uint64_t sid) {
	if (!sid || HasOpenedDoor(sid)) return;
	if (g_openedChapterDoors.size() >= 32) g_openedChapterDoors.erase(g_openedChapterDoors.begin());
	g_openedChapterDoors.push_back(sid);
}

void Rescan() {
	std::vector<std::string> names;
	g_sids = spawners::CarryableSids(names);
	for (auto it = g_known.begin(); it != g_known.end();) {
		const bool keep = std::find(g_sids.begin(), g_sids.end(), it->first) != g_sids.end();
		it = keep ? std::next(it) : g_known.erase(it);
	}
	std::string list;
	for (size_t i = 0; i < names.size() && i < 6; ++i) list += (i ? ", " : "") + names[i];
	Log("objects: %zu carryable planks/ladders%s%s", g_sids.size(), list.empty() ? "" : ": ", list.c_str());
}

void TickDoors(const coop::MeView& me, uint64_t now) {
	if (g_resendDoors && !g_openedChapterDoors.empty()) {
		g_resendDoors = false;
		int sent = 0;
		for (uint64_t sid : g_openedChapterDoors) {
			coop::PushDoorOut(sid);
			++sent;
		}
		if (sent) Log("objects: synced %d already-open doors to partner", sent);
	}
	g_resendDoors = false;

	std::vector<DoorCandidate> candidates;
	AcquireSRWLockExclusive(&g_doorLock);
	candidates.swap(g_doorEvents);
	PruneDoorMap(g_remoteDoors, now, kDoorEchoSuppressMs);
	ReleaseSRWLockExclusive(&g_doorLock);
	PruneDoorMap(g_sentDoors, now, kDoorSentCooldownMs);

	for (uint64_t sid : coop::TakeDoorIn()) {
		if (!sid || HasOpenedDoor(sid)) continue;
		const bool already = std::any_of(g_pendingDoorsIn.begin(), g_pendingDoorsIn.end(),
			[sid](const PendingDoor& d) { return d.sid == sid; });
		if (!already && g_pendingDoorsIn.size() < 16) g_pendingDoorsIn.push_back({ sid, now + kDoorRetryWaitMs });
	}
	if (!g_pendingDoorsIn.empty() && g_dc.sendEvent) {
		std::vector<PendingDoor> keep;
		for (const PendingDoor& d : g_pendingDoorsIn) {
			if (HasOpenedDoor(d.sid)) continue;
			if (!(Call(g_dc.entityExists, { d.sid }) & 1)) {
				if (now < d.until) keep.push_back(d);
				else Log("objects: partner door %016llX is not here", static_cast<unsigned long long>(d.sid));
				continue;
			}
			AcquireSRWLockExclusive(&g_doorLock);
			g_remoteDoors[d.sid] = now;
			ReleaseSRWLockExclusive(&g_doorLock);
			g_sentDoors[d.sid] = now;
			RememberDoor(d.sid);
			Call(g_dc.sendEvent, { Sid("open-door"), d.sid });
			Log("objects: partner opened door %016llX", static_cast<unsigned long long>(d.sid));
		}
		g_pendingDoorsIn = std::move(keep);
	}

	if (candidates.empty() || !g_dc.sendEvent) return;
	for (const DoorCandidate& c : candidates) {
		if (now - c.at > kDoorCandidateTtlMs) continue;
		if (g_sentDoors.find(c.sid) != g_sentDoors.end()) continue;
		AcquireSRWLockShared(&g_doorLock);
		const bool remote = RecentRemoteDoorLocked(c.sid, now);
		ReleaseSRWLockShared(&g_doorLock);
		if (remote) continue;
		if (c.eventSid != Sid("on-door-open")) {
			if (me.cutscene) continue;
			Locator cur{};
			if (!NpcLocator(c.sid, cur) || coop::Dist(cur.pos, me.loc.pos) > kDoorMaxDistM) continue;
		}
		g_sentDoors[c.sid] = now;
		RememberDoor(c.sid);
		coop::PushDoorOut(c.sid);
		Log("objects: opened door %016llX (ev=%016llX) - telling partner",
			static_cast<unsigned long long>(c.sid), static_cast<unsigned long long>(c.eventSid));
	}
}

}  // namespace

bool Init() {
	if (!g_base || BuildTimestamp() != kBuildTimestamp) return false;
	auto res = safetyhook::InlineHook::create(reinterpret_cast<void*>(g_base + kDoorOnEventRva),
		reinterpret_cast<void*>(&Hook_DoorOnEvent));
	if (!res) {
		Log("objects: door hook FAILED at RVA 0x%llX", static_cast<unsigned long long>(kDoorOnEventRva));
		return false;
	}
	g_doorHook = std::move(*res);
	Log("objects: door hook ok at RVA 0x%llX", static_cast<unsigned long long>(kDoorOnEventRva));
	return true;
}

void Reset() { g_reset = true; }
void ResendDoors() { g_resendDoors = true; }

void Tick(bool connected, const coop::MeView& me, uint64_t now) {
	if (g_reset) {
		g_reset = false;
		g_known.clear();
		g_sentDoors.clear();
		g_pendingDoorsIn.clear();
		g_openedChapterDoors.clear();
		AcquireSRWLockExclusive(&g_doorLock);
		g_doorEvents.clear();
		g_remoteDoors.clear();
		ReleaseSRWLockExclusive(&g_doorLock);
	}
	if (!connected || !me.inLevel) {
		// Drain pending hook events while offline so they don't pile up stale.
		AcquireSRWLockExclusive(&g_doorLock);
		g_doorEvents.clear();
		ReleaseSRWLockExclusive(&g_doorLock);
		return;
	}
	TickDoors(me, now);
	if (now - g_lastTick < kTickMs) return;
	g_lastTick = now;
	if (!g_dc.setObjectLocator) return;

	if (!(me.chapter == g_scannedFor)) {
		g_scannedFor = me.chapter;
		g_rescanAt = now + 1500;
		g_rescansLeft = 2;
	}
	if (g_rescansLeft && now >= g_rescanAt) {
		Rescan();
		--g_rescansLeft;
		g_rescanAt = now + 5000;
	}

	for (const coop::ObjectEvent& p : coop::TakeObjectIn()) {
		Known& k = g_known[p.object];
		Locator cur{};
		if (!NpcLocator(p.object, cur)) continue;
		// Don't snatch an object out of the local player's hands while carrying it.
		if (k.seen && coop::Dist(cur.pos, me.loc.pos) < 1.5f && coop::Dist(cur.pos, k.last) > kStillM) continue;
		PlaceNpc(p.object, p.loc.pos, p.loc.rot);
		memcpy(k.sent, p.loc.pos, sizeof(k.sent));
		memcpy(k.last, p.loc.pos, sizeof(k.last));
		k.seen = true;
		Log("objects: partner moved %016llX to (%.1f %.1f %.1f)",
			static_cast<unsigned long long>(p.object), p.loc.pos[0], p.loc.pos[1], p.loc.pos[2]);
	}

	for (uint64_t sid : g_sids) {
		Locator cur{};
		if (!NpcLocator(sid, cur)) continue;
		Known& k = g_known[sid];
		if (!k.seen) {
			memcpy(k.sent, cur.pos, sizeof(k.sent));
			memcpy(k.last, cur.pos, sizeof(k.last));
			k.seen = true;
			continue;
		}
		const bool still = coop::Dist(cur.pos, k.last) < kStillM;
		memcpy(k.last, cur.pos, sizeof(k.last));
		if (still && coop::Dist(cur.pos, k.sent) > kMovedM) {
			memcpy(k.sent, cur.pos, sizeof(k.sent));
			coop::ObjectEvent ev;
			ev.object = sid;
			memcpy(ev.loc.pos, cur.pos, sizeof(ev.loc.pos));
			memcpy(ev.loc.rot, cur.rot, sizeof(ev.loc.rot));
			coop::PushObjectOut(ev);
			Log("objects: moved %016llX to (%.1f %.1f %.1f) - telling partner",
				static_cast<unsigned long long>(sid), cur.pos[0], cur.pos[1], cur.pos[2]);
		}
	}
}

}  // namespace objects
