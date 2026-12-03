#include "coop/partner.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <vector>

#include "coop/follow.hpp"
#include "game/engine.hpp"
#include "game/looks.hpp"
#include "game/spawners.hpp"
#include "log.hpp"
#include "coop/probe.hpp"
#include "ui/menu.hpp"

using namespace engine;
using coop::Loc;

namespace partner {

namespace {

constexpr uint64_t kNetDelayMs = 120, kTestDelayMs = 1000;
constexpr float kTooFar = 300.0f;  // farther: other chapter or unloaded part of the map - wait
constexpr uint64_t kBoxedSymbol = 7;

struct Copy {
	uint64_t npc = 0;
	uintptr_t spawner = 0;
	uint64_t spawnedAt = 0;
	std::string look;             // the look it was made for
	// what was last applied to it
	int demeanor = -1;
	uint64_t weapon = ~0ull;
	uint64_t weaponCheckAt = 0;
	bool aiming = false, flashlight = false;
	uint32_t fullHealth = 0;
};

Copy g_copy;
coop::Follow g_follow;
std::atomic<uint64_t> g_current{ 0 }, g_copyShotAt{ 0 };

// Spawning state, reset at every new checkpoint.
uint64_t g_forTask = 0;
std::vector<spawners::Candidate> g_candidates;
std::vector<uintptr_t> g_bad;       // spawners whose copy vanished or was held back
std::vector<uint64_t> g_putAway;    // hidden old copies: a spawner may hand one back
int g_failures = 0, g_vanished = 0, g_abandons = 0;
uint64_t g_pauseUntil = 0;  // every spawner here is held far away: stop making and hiding copies for a while
uint64_t g_lastTry = 0, g_lastList = 0, g_lookWaitSince = 0, g_lastExistCheck = 0, g_lastFollow = 0, g_lastStance = 0,
	g_lastShot = 0, g_lastHeal = 0, g_lastFar = 0;
bool g_far = false, g_loggedTooFar = false;

Loc ToLoc(const Locator& l) {
	Loc o;
	for (int i = 0; i < 3; ++i) o.pos[i] = l.pos[i];
	for (int i = 0; i < 4; ++i) o.rot[i] = l.rot[i];
	return o;
}

bool CopyLoc(Loc& out) {
	Locator l{};
	if (!NpcLocator(g_copy.npc, l)) return false;
	out = ToLoc(l);
	return true;
}

// No will of its own: the same set as the puppet in TLOU2-Coop. Faction of the chapter's
// companion (or the player's), so enemies hunt it and the player can't grab or strangle it.
void AiOff(uint64_t npc, bool enemiesSee) {
	Call(g_dc.scriptMode, { npc, 2, 1 });
	Call(g_dc.setBlind, { npc, 1 });
	Call(g_dc.setDeaf, { npc, 1 });
	Call(g_dc.setIgnore, { npc, enemiesSee ? 0ull : 1ull });
	uint64_t buddies[4];
	const int n = DarrayNames("all-buddy-npcs", buddies, 4);
	uint64_t faction = 0;
	for (int i = 0; i < n && !faction; ++i)
		if (buddies[i] != npc) faction = Call(g_dc.getFaction, { buddies[i] });
	if (!faction) faction = Call(g_dc.getFaction, { Sid("player") });
	Call(g_dc.setFaction, { npc, faction });
	for (NativeFn off : { g_dc.hitReactions, g_dc.stun, g_dc.dodges }) Call(off, { npc, 0 });
	Call(g_dc.setUnshootable, { npc, 1 });
}

// Can't delete an NPC (kill-entity mid-frame crashed: its animation still ran on another thread):
// hide it, no physics, and park it 1 km under the level.
void PutAway(const char* why) {
	const uint64_t npc = g_copy.npc;
	if (!npc) return;
	Loc at{};
	const bool haveLoc = CopyLoc(at);
	Call(g_dc.setVisible, { npc, 0 });
	if (const uint64_t none = Call(g_dc.newBoxedValue, { kBoxedSymbol, 0 })) Call(g_dc.sendEvent, { Sid("unphysicalize"), npc, none });
	if (haveLoc) {
		at.pos[1] -= 1000.0f;
		PlaceNpc(npc, at.pos, at.rot);
	}
	if (g_putAway.size() < 64) g_putAway.push_back(npc);
	Log("partner: copy %016llX put away (%s)", static_cast<unsigned long long>(npc), why);
	g_copy = {};
	g_current = 0;
	g_follow.Reset();
}

void Forget(const char* why) {  // the game removed it itself (death, reload)
	if (!g_copy.npc) return;
	Log("partner: copy %016llX gone (%s)", static_cast<unsigned long long>(g_copy.npc), why);
	g_copy = {};
	g_current = 0;
	g_follow.Reset();
}

bool Spawn(const std::string& look, const std::string& ownLook, const Loc& at, bool enemiesSee, uint64_t now) {
	const std::string hero = looks::HeroName(look);
	if (g_candidates.empty() && now - g_lastList >= 10000) {
		g_lastList = now;
		// Copies from free spawners vanished twice: the free ones are in an inactive part of the location.
		// Then use spawners whose own NPC lives now (Jackson: that gave Joel's copy at the host).
		const bool liveOnly = g_vanished >= 2;
		g_candidates = spawners::FindCopyCandidates(hero, g_bad, liveOnly);
		Log("partner: %zu spawners to make %s's copy from%s", g_candidates.size(), hero.empty() ? "the partner" : hero.c_str(),
			liveOnly ? " (spawners of living people)" : "");
	}
	uint64_t buddies[8];
	const int nBuddies = DarrayNames("all-buddy-npcs", buddies, 8);
	std::vector<std::string> lookFallbacks;
	auto addLook = [&](const std::string& l) {
		if (!l.empty() && std::find(lookFallbacks.begin(), lookFallbacks.end(), l) == lookFallbacks.end()) lookFallbacks.push_back(l);
	};
	addLook(look);
	addLook(ownLook);
	addLook(spawners::ArtOfHero(hero));
	for (int tries = 0; tries < 3 && !g_candidates.empty(); ++tries) {
		const spawners::Candidate c = g_candidates.front();
		g_candidates.erase(g_candidates.begin());
		// The look of the other sex on this skeleton T-poses: then it keeps its own look.
		const std::vector<std::string> emptyLooks;
		const std::vector<std::string>& tryLooks = looks::SameSex(c.art, hero) ? lookFallbacks : emptyLooks;
		const uint64_t npc = spawners::SpawnCopy(c, tryLooks, at.pos, at.rot);
		const bool isBuddy = std::find(buddies, buddies + nBuddies, npc) != buddies + nBuddies;
		const bool reused = std::find(g_putAway.begin(), g_putAway.end(), npc) != g_putAway.end();
		if (!npc || isBuddy || reused) {
			Log("partner: %s (%s) gave %s", c.name.c_str(), c.art.c_str(), !npc ? "nothing" : isBuddy ? "a real companion - skipped" : "an old copy back");
			g_bad.push_back(c.spawner);
			continue;
		}
		AiOff(npc, enemiesSee);
		g_copy = {};
		g_copy.npc = npc;
		g_copy.spawner = c.spawner;
		g_copy.spawnedAt = now;
		g_copy.look = look;
		g_current = npc;
		g_follow.Reset();
		Log("partner: copy %016llX from %s (%s), look %s", static_cast<unsigned long long>(npc), c.name.c_str(), c.art.c_str(),
			tryLooks.empty() ? "its own" : tryLooks.front().c_str());
		return true;
	}
	return false;
}

std::atomic<bool> g_puppetOn{ false };  // F11
bool g_wasPuppet = false;

// Puppet mode: no walking of its own - every frame exactly where the partner was, facing the same way.
void Puppet(const Loc& target) {
	PlaceNpc(g_copy.npc, target.pos, target.rot);
}

void Follow(const Loc& target, uint64_t delay, uint64_t now) {
	if (now - g_lastFollow < 100) return;
	g_lastFollow = now;
	coop::FollowInput in;
	in.now = now;
	in.target = target;
	in.spawnedAt = g_copy.spawnedAt;
	in.canPull = g_dc.setObjectLocator != nullptr;
	if (!CopyLoc(in.cur) || !coop::PartnerAt(now, delay + 250, in.before)) return;
	const CameraView view = CurrentView();
	in.onScreen = Seen(view, in.cur.pos, 40.0f) || Seen(view, target.pos, 40.0f);
	const coop::FollowCmd cmd = g_follow.Step(in);
	if (cmd.pull) PlaceNpc(g_copy.npc, cmd.pullPos, in.cur.rot);
	switch (cmd.kind) {
	case coop::FollowCmd::Snap:
		PlaceNpc(g_copy.npc, target.pos, target.rot);
		Log("partner: snapped (%.1f m behind)", cmd.err);
		break;
	case coop::FollowCmd::Settle:
		PlaceNpc(g_copy.npc, target.pos, target.rot);
		break;
	case coop::FollowCmd::Move:
		if (const uint64_t frame = BoundFrame(cmd.goal, target.rot))
			Call(g_dc.moveTo, { g_copy.npc, frame, static_cast<uint64_t>(cmd.mode), 0, 0, 0, 0, 0 });
		break;
	case coop::FollowCmd::Abandon:
		Log("partner: the game keeps the copy at its spawner (%.0f m away) - another spawner", cmd.err);
		g_bad.push_back(g_copy.spawner);
		PutAway("held at its spawner");
		g_lastTry = now - 2000;
		// Military district: 50 spawners, all held 135 m away - making and hiding one every 1.5 s lagged the game.
		if (++g_abandons >= 3) {
			g_abandons = 0;
			g_pauseUntil = now + 20000;
			Log("partner: copies keep being pulled away here - next try in 20 s");
		}
		break;
	case coop::FollowCmd::None:
		break;
	}
}

// Stance, weapon, aim, flashlight: applied when they change (each call restarts NPC animation).
void Stance(const coop::PartnerView& p, const Loc& target, uint64_t now) {
	if (now - g_lastStance < 100) return;
	g_lastStance = now;
	const uint64_t npc = g_copy.npc;
	const int demeanor = p.crouch ? 3 : (p.aim && p.weapon ? 2 : 0);  // 0 ambient, 2 aggressive, 3 crouch: a NUMBER
	if (demeanor != g_copy.demeanor) {
		Call(g_dc.setDemeanor, { npc, static_cast<uint64_t>(demeanor), 0 });
		g_copy.demeanor = demeanor;
	}
	// Weapon in hand = the partner's (npc-fire-weapon needs one). Re-check twice a second: the game
	// sometimes takes it away.
	if (p.weapon != g_copy.weapon || now - g_copy.weaponCheckAt >= 500) {
		g_copy.weaponCheckAt = now;
		const uint64_t had = Call(g_dc.npcWeapon, { npc });
		if (had != p.weapon) {
			if (had) Call(g_dc.destroyWeapon, { npc });
			if (p.weapon) Call(g_dc.giveWeapon, { npc, p.weapon, 999, 1 });
			if (p.weapon != g_copy.weapon)
				Log("partner: weapon %016llX -> %016llX", static_cast<unsigned long long>(had), static_cast<unsigned long long>(p.weapon));
			g_copy.aiming = false;
		}
		g_copy.weapon = p.weapon;
	}
	const bool aim = p.aim && p.weapon && !p.crouch;
	if (aim != g_copy.aiming) {
		Call(aim ? g_dc.weaponUp : g_dc.weaponDown, { npc });
		if (!aim && g_dc.clearAimAt) Call(g_dc.clearAimAt, { npc });
		g_copy.aiming = aim;
	}
	if (g_copy.aiming && g_dc.aimAtPoint) {
		const float pitch = std::clamp(p.aimPitch, -1.2f, 1.2f);
		const float* q = target.rot;
		float hx = 2.0f * (q[0] * q[2] + q[3] * q[1]);
		float hz = 1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]);
		const float hlen = std::sqrt(hx * hx + hz * hz);
		if (hlen > 1e-4f) {
			hx /= hlen;
			hz /= hlen;
		} else {
			hx = 0.0f;
			hz = 1.0f;
		}
		const float cp = std::cos(pitch), sp = std::sin(pitch);
		if (const uint64_t pt = Call(g_dc.allocVector, { F(target.pos[0] + hx * cp * 20.0f), F(target.pos[1] + 1.35f + sp * 20.0f),
				F(target.pos[2] + hz * cp * 20.0f), F(1.0f), 0 }))
			Call(g_dc.aimAtPoint, { npc, pt, F(0.15f), 0 });
	}
	if (g_dc.setPropFlashlight && p.flashlight != g_copy.flashlight) {
		Call(g_dc.setPropFlashlight, { npc, p.flashlight ? 1ull : 0ull });
		g_copy.flashlight = p.flashlight;
	}
}

void Extras(const Config& cfg, const coop::PartnerView& p, const coop::MeView& me, uint64_t now) {
	const uint64_t npc = g_copy.npc;
	// The partner shoots: so does the copy (its bullets are for show: enemies.cpp undoes their damage).
	if (p.firing && cfg.enemiesSeePartner && now - g_lastShot >= 180 && Call(g_dc.npcWeapon, { npc })) {
		g_lastShot = now;
		g_copyShotAt = now;
		Call(g_dc.fireWeapon, { npc });
	}
	// Enemies hit the copy: keep it at the health it was born with.
	if (now - g_lastHeal >= 200) {
		g_lastHeal = now;
		const uint32_t h = static_cast<uint32_t>(Call(g_dc.getHealth, { npc }));
		if (!g_copy.fullHealth) g_copy.fullHealth = h;
		else if (AsFloat(h) > 0.0f && AsFloat(h) < AsFloat(g_copy.fullHealth)) Call(g_dc.setHealth, { npc, g_copy.fullHealth });
	}
	// Outline through walls when far (the game keeps a highlight one frame: every frame while far).
	if (cfg.partnerOutline && p.connected) {
		if (now - g_lastFar >= 300) {
			g_lastFar = now;
			Loc them{};
			g_far = me.inLevel && CopyLoc(them) && coop::Dist(me.loc.pos, them.pos) > 12.0f;
		}
		if (g_far)
			if (const uint64_t color = Call(g_dc.allocColor, { F(0.55f), F(0.8f), F(1.0f), F(1.0f), 0 })) Call(g_dc.highlight, { npc, 0, color });
	}
	// Partner's throws (bricks, bottles, molotovs, bombs).
	for (coop::ThrowEvent t : coop::TakeThrowIn()) {
		if (!g_dc.throwProjectile || me.cutscene) break;
		if (p.test && !p.connected) {
			Loc cur{};
			if (!CopyLoc(cur)) continue;
			t.from[0] = cur.pos[0];
			t.from[1] = cur.pos[1] + 1.5f;
			t.from[2] = cur.pos[2];
		}
		const uint64_t from = Call(g_dc.allocVector, { F(t.from[0]), F(t.from[1]), F(t.from[2]), F(1.0f), 0 });
		const uint64_t to = Call(g_dc.allocVector, { F(t.to[0]), F(t.to[1]), F(t.to[2]), F(1.0f), 0 });
		if (from && to) Call(g_dc.throwProjectile, { from, to, t.item, F(-1.0f) });
	}
	// Medkit healing gesture.
	static bool healShown = false;
	if (p.healing && !healShown && !me.cutscene && g_dc.gesture && g_dc.gestureParams) {
		const uint64_t params = Call(g_dc.gestureParams, {});
		Call(g_dc.gesture, { npc, Sid("npc-heal"), params });
	}
	healShown = p.healing;
}

}  // namespace

uint64_t Current() { return g_current; }
void TogglePuppet() { g_puppetOn = !g_puppetOn; }
uint64_t LastCopyShotMs() { return g_copyShotAt; }

void Tick(const Config& cfg, const coop::PartnerView& p, const coop::MeView& me, uint64_t now) {
	const bool wanted = (p.connected || p.test) && me.inLevel && !probe::Active();  // the figure is the partner
	if (!wanted) {
		if (g_copy.npc && me.inLevel) PutAway("partner gone");
		else if (g_copy.npc) Forget("level unloaded");
		return;
	}
	if (me.chapter.task && me.chapter.task != g_forTask) {  // new checkpoint: fresh spawner choice
		g_forTask = me.chapter.task;
		g_candidates.clear();
		g_bad.clear();
		g_putAway.clear();
		g_failures = g_vanished = 0;
		g_lastList = 0;
	}
	// Still there? Often right after spawning (the level may remove it at once), then twice a second.
	// entity-exists? says "no" for a live copy in some places (Jackson): alive = the game gives its position.
	if (g_copy.npc && (now - g_copy.spawnedAt < 500 || now - g_lastExistCheck >= 500)) {
		g_lastExistCheck = now;
		Loc l{};
		if (!(Call(g_dc.entityExists, { g_copy.npc }) & 1) && !CopyLoc(l)) {
			const bool instant = now - g_copy.spawnedAt < 2500;
			if (instant) {
				g_bad.push_back(g_copy.spawner);
				++g_vanished;
				g_lastTry = now - 2000;  // next spawner in 1 s
			}
			Forget(instant ? "removed by the level right after spawning" : "death or checkpoint reload");
		}
	}
	const uint64_t delay = p.connected ? kNetDelayMs : kTestDelayMs;
	Loc target{};
	if (!coop::PartnerAt(now, delay, target)) return;
	const bool tooFar = coop::Dist(me.loc.pos, target.pos) > kTooFar;
	if (tooFar != g_loggedTooFar) {
		g_loggedTooFar = tooFar;
		Log(tooFar ? "partner: more than 300 m away - waiting" : "partner: near again");
	}
	if (tooFar || p.cutscene || me.cutscene) return;  // a position in a cutscene is not a place on the map

	if (!g_copy.npc) {
		if (now < g_pauseUntil || now - g_lastTry < (g_failures >= 7 ? 15000u : 3000u)) return;
		// The partner's look comes with their poses: wait briefly, then fall back to our own hero look.
		if (p.look.empty() && p.connected) {
			if (!g_lookWaitSince) g_lookWaitSince = now;
			if (now - g_lookWaitSince < 2000) return;
		}
		g_lookWaitSince = 0;
		g_lastTry = now;
		const std::string look = p.test || p.look.empty() ? me.look : p.look;
		Loc at = target;
		if (p.test) at.pos[0] += 1.5f;
		if (!Spawn(look, me.look, at, cfg.enemiesSeePartner, now)) {
			if (++g_failures == 7) Log("partner: no NPC here to make a copy from - retrying every 15 s");
		} else {
			g_failures = 0;
		}
		return;
	}
	if (p.connected && !p.look.empty() && looks::HeroName(p.look) != looks::HeroName(g_copy.look)) {
		PutAway("partner hero changed");
		return;
	}
	if (now - g_copy.spawnedAt > 2500) g_vanished = 0;
	if (now - g_copy.spawnedAt > 30000) g_abandons = 0;
	const bool puppet = g_puppetOn.load();
	if (puppet != g_wasPuppet) {
		g_wasPuppet = puppet;
		g_follow.Reset();
		Log("partner: puppet mode %s", puppet ? "on" : "off");
		menu::Notify(puppet ? "Puppet mode on (F11 - off)" : "Puppet mode off", puppet ? "Режим марионетки включён (F11 - выкл.)" : "Режим марионетки выключен");
	}
	if (puppet) Puppet(target);
	else Follow(target, delay, now);
	if (!g_copy.npc) return;  // abandoned
	Stance(p, target, now);
	Extras(cfg, p, me, now);
}

}  // namespace partner
