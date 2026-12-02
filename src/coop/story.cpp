#include "coop/story.hpp"

#include <algorithm>
#include <cmath>

#include "coop/enemies.hpp"
#include "coop/objects.hpp"
#include "game/engine.hpp"
#include "game/spawners.hpp"
#include "log.hpp"
#include "ui/menu.hpp"

using namespace engine;

namespace story {

namespace {

constexpr uint64_t kChapterMs = 33, kStanceMs = 100, kLookMs = 3000, kHealthMs = 200, kDifficultyMs = 2000;
constexpr uint64_t kShotHoldMs = 120;      // a one-frame shot must survive until the next pose packet
constexpr uint64_t kPartnerDelayMs = 120, kTestDelayMs = 1000;  // the delays the copy follows with
constexpr uint64_t kJoinTimeoutMs = 90000, kJoinSettleMs = 2500, kJoinAfterReadyMs = 1500;
constexpr float kJoinNearM = 40.0f;        // loaded this close to the partner: no teleport (floor may not be loaded yet)
constexpr float kBelowM = 25.0f;           // partner far below: falling under the map, don't follow

uint64_t g_lastChapter = 0, g_lastStance = 0, g_lastLook = 0, g_lastHealth = 0, g_lastDifficulty = 0;
uint64_t g_shotAt = 0, g_ammoOf = 0, g_lookGroup = 0;
int64_t g_lastAmmo = -1;
int g_ownDifficulty = -1;
bool g_seenAlive = false, g_deadNow = false, g_wasInLevel = false;
coop::MeView g_me;

bool IsThrowable(uint64_t w) {
	return w == Sid("t1x-brick") || w == Sid("t1x-bottle") || w == Sid("t1x-molotov") || w == Sid("t1x-nail-bomb") ||
		w == Sid("t1x-smoke-bomb") || w == Sid("brick") || w == Sid("bottle") || w == Sid("molotov") || w == Sid("smoke-bomb");
}

// A chapter load the mod started.
struct Join {
	uint64_t startedAt = 0, readyAt = 0;
	Chapter target, startChapter;
	bool sawUnload = false;
	bool own = false;   // own checkpoint (shared death): no teleport after
} g_join;

void ReadStance(const coop::PartnerView& partner, uint64_t now) {
	if (now - g_lastStance < kStanceMs) return;
	g_lastStance = now;
	g_me.weapon = Call(g_dc.playerWeapon, {});
	g_me.crouch = Call(g_dc.isCrouched, {}) & 1;
	g_me.aim = Call(g_dc.isAiming, {}) & 1;
	g_me.flashlight = g_dc.flashlightOn && (Call(g_dc.flashlightOn, {}) & 1);
	if (g_me.aim) {
		const CameraView view = CurrentView();
		if (view.ok) g_me.aimPitch = std::asin(std::clamp(view.fwd[1], -0.98f, 0.98f));
	} else {
		g_me.aimPitch = 0.0f;
	}
	// A shot or throw: the firing flag, or less ammo in the same item.
	const bool flag = Call(g_dc.isFiring, {}) & 1;
	bool spent = false;
	if (g_dc.totalAmmo && g_me.weapon) {
		const int64_t ammo = static_cast<int32_t>(Call(g_dc.totalAmmo, { g_me.weapon }));
		spent = g_me.weapon == g_ammoOf && g_lastAmmo >= 0 && ammo < g_lastAmmo;
		g_ammoOf = g_me.weapon;
		g_lastAmmo = ammo;
	}
	if (spent && IsThrowable(g_me.weapon)) {
		spent = false;
		const CameraView cam = CurrentView();
		if (cam.ok) {
			coop::ThrowEvent t;
			t.item = g_me.weapon;
			t.from[0] = g_me.loc.pos[0];
			t.from[1] = g_me.loc.pos[1] + 1.5f;
			t.from[2] = g_me.loc.pos[2];
			for (int i = 0; i < 3; ++i) t.to[i] = cam.cam.pos[i] + cam.fwd[i] * 15.0f;
			coop::PushThrowOut(t);
			if (partner.test && !partner.connected) coop::PushThrowIn(t);
			Log("me: threw %016llX", static_cast<unsigned long long>(g_me.weapon));
		}
	}
	if (flag || spent) g_shotAt = now;
}

void ReadLook(uint64_t now) {
	const uint64_t group = Call(g_dc.artGroup, { Sid("player") });
	if (now - g_lastLook < kLookMs && group == g_lookGroup && !g_me.look.empty()) return;
	g_lastLook = now;
	if (group == g_lookGroup && !g_me.look.empty()) return;  // walking the spawners only when it changed
	g_lookGroup = group;
	const std::string look = spawners::PlayerLook(g_me.loc.pos);
	if (look != g_me.look) Log("me: look %s", look.empty() ? "(unknown)" : look.c_str());
	g_me.look = look;
}

// Own death: health 0 after it was seen above 0 (a wrong read that always gives 0 must not send
// "died" again and again and reload the partner).
void ReadHealth(uint64_t now) {
	if (now - g_lastHealth < kHealthMs) return;
	g_lastHealth = now;
	const int health = static_cast<int>(Call(g_dc.playerHealth, {}));
	if (health > 0) {
		g_seenAlive = true;
		g_deadNow = false;
	} else if (g_seenAlive && !g_deadNow) {
		g_deadNow = true;
		coop::SetMyDeath();
		Log("death: I died");
	}
	if (g_dc.healProgress) {
		const float p = AsFloat(Call(g_dc.healProgress, {}));
		g_me.healing = std::isfinite(p) && p > 0.0f && p < 1.0f;
	}
}

void SyncDifficulty(const coop::PartnerView& partner, uint64_t now) {
	if (!g_dc.getDifficulty || !g_dc.setDifficulty || now - g_lastDifficulty < kDifficultyMs) return;
	g_lastDifficulty = now;
	const int mine = static_cast<int>(Call(g_dc.getDifficulty, {}));
	g_me.difficulty = mine;
	const int want = partner.connected && !partner.host ? partner.difficulty : -1;
	if (want >= 0 && want < 16 && want != mine) {
		if (g_ownDifficulty < 0) g_ownDifficulty = mine;
		Call(g_dc.setDifficulty, { static_cast<uint64_t>(want) });
		Log("difficulty: %d -> host's %d", mine, want);
	} else if (want < 0 && g_ownDifficulty >= 0) {
		if (g_ownDifficulty != mine) Call(g_dc.setDifficulty, { static_cast<uint64_t>(g_ownDifficulty) });
		Log("difficulty: back to my own %d", g_ownDifficulty);
		g_ownDifficulty = -1;
	}
}

bool PartnerPos(const coop::PartnerView& p, uint64_t now, coop::Loc& out) {
	return coop::PartnerAt(now, p.test && !p.connected ? kTestDelayMs : kPartnerDelayMs, out);
}

void TeleportToPartner(const coop::PartnerView& p, uint64_t now) {
	if (g_me.cutscene || p.cutscene) {
		Log("F7: not now - a cutscene is playing");
		menu::Notify("Not now: a cutscene is playing", "Не сейчас: идёт катсцена");
		return;
	}
	coop::Loc to;
	if (!(p.connected || p.test) || !PartnerPos(p, now, to)) {
		Log("F7: no partner position");
		menu::Notify("No partner to go to", "Напарника нет");
		return;
	}
	if (to.pos[1] < g_me.loc.pos[1] - kBelowM) {
		Log("F7: not now - the partner is %.0f m below me (falling under the map?)", g_me.loc.pos[1] - to.pos[1]);
		return;
	}
	to.pos[0] += 1.0f;
	const bool ok = TeleportPlayer(to.pos, to.rot);
	Log("F7: teleport to (%.1f %.1f %.1f) %s", to.pos[0], to.pos[1], to.pos[2], ok ? "sent" : "FAILED");
}

void StartJoin(const Chapter& c, bool own, uint64_t now) {
	if (!c) {
		Log(own ? "F5: my chapter is unknown yet" : "F5: the partner's chapter is unknown");
		return;
	}
	if (g_join.startedAt && now - g_join.startedAt < kJoinSettleMs) return;  // one load at a time
	Log("story: loading %s chapter %016llX task %016llX", own ? "my own" : "the partner's",
		static_cast<unsigned long long>(c.node), static_cast<unsigned long long>(c.task));
	PlayChapter(c);
	g_join = { now, 0, c, g_me.chapter, !g_me.inLevel, own };
	enemies::Reset();
	objects::Reset();
}

// After the load: the level actually reloaded, the player exists and the chapter node matches ->
// 1.5 s more, then to the partner unless already close.
void FinishJoin(const coop::PartnerView& p, uint64_t now) {
	if (!g_join.startedAt) return;
	if (now - g_join.startedAt > kJoinTimeoutMs) {
		Log("story: gave up waiting for the load to finish");
		g_join = {};
		return;
	}
	if (!g_me.inLevel || !(g_me.chapter == g_join.startChapter)) g_join.sawUnload = true;
	const bool reloaded = g_join.sawUnload || now - g_join.startedAt > 8000;
	const bool ready = now - g_join.startedAt > kJoinSettleMs && reloaded && g_me.inLevel &&
		g_me.chapter && g_me.chapter.node == g_join.target.node && !g_me.cutscene;
	if (!ready) {
		g_join.readyAt = 0;
		return;
	}
	if (!g_join.readyAt) g_join.readyAt = now;
	if (now - g_join.readyAt < kJoinAfterReadyMs) return;
	const bool own = g_join.own;
	g_join = {};
	coop::Loc partner;
	if (own || !p.connected || !PartnerPos(p, now, partner)) {
		Log("story: chapter loaded");
		return;
	}
	const float d = coop::Dist(g_me.loc.pos, partner.pos);
	if (d < kJoinNearM) {
		Log("story: chapter loaded, %.1f m from the partner - no teleport", d);
		return;
	}
	TeleportToPartner(p, now);
}

void DoRequests(const coop::PartnerView& p, uint64_t now) {
	const coop::Requests r = coop::TakeRequests();
	if (r.resetEnemies) {
		enemies::Reset();
		objects::Reset();
	}
	if (r.resendDead) {
		enemies::ResendDead();
		objects::ResendDoors();
	}
	// Player natives in the main menu crashed: only the chapter load works there.
	if (r.loadChapter) StartJoin(r.loadChapter, false, now);
	else if (r.loadPartnerChapter) StartJoin(p.chapter, false, now);
	if (!g_me.inLevel) return;
	if (r.reloadOwn && !g_deadNow && !g_join.startedAt) {
		Log("death: the partner died - reloading my checkpoint to restart together");
		StartJoin(g_me.chapter, true, now);
	}
	if (r.teleportToPartner) TeleportToPartner(p, now);
}

}  // namespace

uint64_t LastOwnShotMs() { return g_shotAt; }
bool Loading() { return g_join.startedAt != 0; }

void Tick(const Config&, const coop::PartnerView& partner, coop::MeView& me, uint64_t now) {
	Locator l{};
	g_me.inLevel = PlayerLocator(l);
	if (g_me.inLevel) {
		for (int i = 0; i < 3; ++i) g_me.loc.pos[i] = l.pos[i];
		for (int i = 0; i < 4; ++i) g_me.loc.rot[i] = l.rot[i];
	}
	if (g_me.inLevel != g_wasInLevel) {
		g_wasInLevel = g_me.inLevel;
		Log("me: %s", g_me.inLevel ? "in the level" : "left the level (menu / loading)");
		g_seenAlive = g_deadNow = false;
		g_ammoOf = 0;
		g_lastAmmo = -1;
		g_lookGroup = 0;
		if (!g_me.inLevel) {
			enemies::Reset();
			objects::Reset();
		}
	}
	if (now - g_lastChapter >= kChapterMs) {
		g_lastChapter = now;
		const Chapter c = CurrentChapter();
		if (!(c == g_me.chapter))
			Log("story: chapter %016llX task %016llX", static_cast<unsigned long long>(c.node), static_cast<unsigned long long>(c.task));
		g_me.chapter = c;
		const bool cut = g_me.inLevel && InCutscene();
		if (cut != g_me.cutscene) Log("story: cutscene %s", cut ? "started" : "ended");
		g_me.cutscene = cut;
	}
	if (g_me.inLevel) {
		ReadStance(partner, now);
		ReadLook(now);
		ReadHealth(now);
		SyncDifficulty(partner, now);
		g_me.firing = g_shotAt && now - g_shotAt < kShotHoldMs;
	} else {
		g_me.weapon = 0;
		g_me.firing = g_me.crouch = g_me.aim = g_me.flashlight = g_me.healing = false;
		g_me.difficulty = -1;
	}
	DoRequests(partner, now);
	FinishJoin(partner, now);
	coop::SetMe(g_me);
	me = g_me;
}

}  // namespace story
