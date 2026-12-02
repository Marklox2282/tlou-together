#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "coop/state.hpp"

namespace coop {

namespace {
SRWLOCK g_lock = SRWLOCK_INIT;
PartnerView g_partner;
MeView g_me;
Trail g_trail;
Requests g_requests;
std::vector<EnemyEvent> g_enemyOut, g_enemyIn;
std::vector<NpcPosEvent> g_npcPosOut, g_npcPosIn;
std::vector<ObjectEvent> g_objectOut, g_objectIn;
std::vector<uint64_t> g_doorOut, g_doorIn;
std::vector<ThrowEvent> g_throwOut, g_throwIn;
bool g_myDeath = false;

struct Lock {
	Lock() { AcquireSRWLockExclusive(&g_lock); }
	~Lock() { ReleaseSRWLockExclusive(&g_lock); }
};
}  // namespace

void SetPartner(const PartnerView& p) { Lock l; g_partner = p; }
PartnerView GetPartner() { Lock l; return g_partner; }
void SetMe(const MeView& m) { Lock l; g_me = m; }
MeView GetMe() { Lock l; return g_me; }

void RecordPartner(uint64_t nowMs, const Loc& loc, uint32_t senderMs) { Lock l; g_trail.Record(nowMs, loc, senderMs); }
bool PartnerAt(uint64_t nowMs, uint64_t delayMs, Loc& out) { Lock l; return g_trail.At(nowMs, delayMs, out); }
void ClearPartnerTrail() { Lock l; g_trail.Clear(); }

void Request(void (*edit)(Requests&)) { Lock l; edit(g_requests); }
Requests TakeRequests() {
	Lock l;
	Requests r = g_requests;
	g_requests = {};
	return r;
}
void RequestLoadChapter(const engine::Chapter& c) { Lock l; g_requests.loadChapter = c; }

void PushEnemyOut(const EnemyEvent& e) { Lock l; if (g_enemyOut.size() < 1024) g_enemyOut.push_back(e); }
std::vector<EnemyEvent> TakeEnemyOut() { Lock l; std::vector<EnemyEvent> v; v.swap(g_enemyOut); return v; }
void PushEnemyIn(const EnemyEvent& e) { Lock l; if (g_enemyIn.size() < 1024) g_enemyIn.push_back(e); }
std::vector<EnemyEvent> TakeEnemyIn() { Lock l; std::vector<EnemyEvent> v; v.swap(g_enemyIn); return v; }

void PushNpcPosOut(const NpcPosEvent& e) { Lock l; if (g_npcPosOut.size() < 256) g_npcPosOut.push_back(e); }
std::vector<NpcPosEvent> TakeNpcPosOut() { Lock l; std::vector<NpcPosEvent> v; v.swap(g_npcPosOut); return v; }
void PushNpcPosIn(const NpcPosEvent& e) { Lock l; if (g_npcPosIn.size() < 256) g_npcPosIn.push_back(e); }
std::vector<NpcPosEvent> TakeNpcPosIn() { Lock l; std::vector<NpcPosEvent> v; v.swap(g_npcPosIn); return v; }

void PushObjectOut(const ObjectEvent& e) { Lock l; if (g_objectOut.size() < 64) g_objectOut.push_back(e); }
std::vector<ObjectEvent> TakeObjectOut() { Lock l; std::vector<ObjectEvent> v; v.swap(g_objectOut); return v; }
void PushObjectIn(const ObjectEvent& e) { Lock l; if (g_objectIn.size() < 64) g_objectIn.push_back(e); }
std::vector<ObjectEvent> TakeObjectIn() { Lock l; std::vector<ObjectEvent> v; v.swap(g_objectIn); return v; }

void PushDoorOut(uint64_t door) { Lock l; if (g_doorOut.size() < 64) g_doorOut.push_back(door); }
std::vector<uint64_t> TakeDoorOut() { Lock l; std::vector<uint64_t> v; v.swap(g_doorOut); return v; }
void PushDoorIn(uint64_t door) { Lock l; if (g_doorIn.size() < 64) g_doorIn.push_back(door); }
std::vector<uint64_t> TakeDoorIn() { Lock l; std::vector<uint64_t> v; v.swap(g_doorIn); return v; }

void PushThrowOut(const ThrowEvent& e) { Lock l; if (g_throwOut.size() < 16) g_throwOut.push_back(e); }
std::vector<ThrowEvent> TakeThrowOut() { Lock l; std::vector<ThrowEvent> v; v.swap(g_throwOut); return v; }
void PushThrowIn(const ThrowEvent& e) { Lock l; if (g_throwIn.size() < 16) g_throwIn.push_back(e); }
std::vector<ThrowEvent> TakeThrowIn() { Lock l; std::vector<ThrowEvent> v; v.swap(g_throwIn); return v; }

Config g_config;
void SetConfig(const Config& c) { Lock l; g_config = c; }
Config GetConfig() { Lock l; return g_config; }

void SetMyDeath() { Lock l; g_myDeath = true; }
bool TakeMyDeath() { Lock l; const bool d = g_myDeath; g_myDeath = false; return d; }

}  // namespace coop
