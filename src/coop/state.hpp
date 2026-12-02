#pragma once
// What the two mod threads share. The frame thread (main thread, end of frame) runs the network;
// the script thread (inside the game's script interpreter, once per frame) calls the game. They
// exchange copies of these structs under one lock - nothing else is shared.
#include <cstdint>
#include <string>
#include <vector>

#include "config.hpp"
#include "coop/trail.hpp"
#include "game/engine.hpp"

namespace coop {

// The partner, as the network last told us (frame thread writes, script thread reads).
struct PartnerView {
	bool connected = false;     // a real partner over the network
	bool test = false;          // F10: a test copy follows the own player with a delay
	bool host = false;          // I am the host of this session
	std::string name, look;
	uint64_t weapon = 0;
	float aimPitch = 0.0f;
	bool firing = false, crouch = false, aim = false, flashlight = false, healing = false;
	bool inGame = false, cutscene = false;
	int difficulty = -1;
	engine::Chapter chapter;
};

// The own player, read in the script thread (script thread writes, frame thread reads).
struct MeView {
	bool inLevel = false;
	Loc loc;
	uint64_t weapon = 0;
	float aimPitch = 0.0f;
	bool firing = false, crouch = false, aim = false, flashlight = false, healing = false, cutscene = false;
	int difficulty = -1;
	std::string look;
	engine::Chapter chapter;
};

struct EnemyEvent {
	uint64_t npc = 0;
	float health = 0;
	bool dead = false;
};

struct NpcPosEvent {
	uint64_t npc = 0;
	Loc loc;
};

struct ObjectEvent {
	uint64_t object = 0;
	Loc loc;
};

struct ThrowEvent {
	uint64_t item = 0;
	float from[3]{}, to[3]{};
};

// One-shot requests to the script thread.
struct Requests {
	bool teleportToPartner = false;  // F7
	bool loadPartnerChapter = false; // F5 / auto
	engine::Chapter loadChapter;     // explicit chapter to load (guest from the menu)
	bool reloadOwn = false;          // shared death
	bool resendDead = false;         // both in the same chapter now: tell the partner who is dead / open doors
	bool resetEnemies = false;       // new connection
};

void SetPartner(const PartnerView& p);
PartnerView GetPartner();
void SetMe(const MeView& m);
MeView GetMe();

// Partner positions: frame thread records, script thread samples.
void RecordPartner(uint64_t nowMs, const Loc& l, uint32_t senderMs);
bool PartnerAt(uint64_t nowMs, uint64_t delayMs, Loc& out);
void ClearPartnerTrail();

void Request(void (*edit)(Requests&));
Requests TakeRequests();
void RequestLoadChapter(const engine::Chapter& c);

void PushEnemyOut(const EnemyEvent& e);   // script -> network
std::vector<EnemyEvent> TakeEnemyOut();
void PushEnemyIn(const EnemyEvent& e);    // network -> script
std::vector<EnemyEvent> TakeEnemyIn();

void PushNpcPosOut(const NpcPosEvent& e);
std::vector<NpcPosEvent> TakeNpcPosOut();
void PushNpcPosIn(const NpcPosEvent& e);
std::vector<NpcPosEvent> TakeNpcPosIn();

void PushObjectOut(const ObjectEvent& e);
std::vector<ObjectEvent> TakeObjectOut();
void PushObjectIn(const ObjectEvent& e);
std::vector<ObjectEvent> TakeObjectIn();

void PushDoorOut(uint64_t door);
std::vector<uint64_t> TakeDoorOut();
void PushDoorIn(uint64_t door);
std::vector<uint64_t> TakeDoorIn();

void PushThrowOut(const ThrowEvent& e);
std::vector<ThrowEvent> TakeThrowOut();
void PushThrowIn(const ThrowEvent& e);
std::vector<ThrowEvent> TakeThrowIn();

void SetMyDeath();     // script thread: the own player just died
bool TakeMyDeath();    // frame thread

void SetConfig(const Config& c);  // the ini, re-read when the network starts
Config GetConfig();

}  // namespace coop
