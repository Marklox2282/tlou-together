#include "coop/probe.hpp"

#include <atomic>
#include <string>

#include "coop/mirror.hpp"
#include "game/engine.hpp"
#include "game/looks.hpp"
#include "game/spawners.hpp"
#include "log.hpp"
#include "ui/menu.hpp"

using namespace engine;

namespace probe {

namespace {

// spawn-object as read from the game's code: (A, B, bound-frame, name string, flag). B is resolved
// to a process type; A is most likely the art group. Unknown which is which, so both orders are tried.
struct Variant {
	const char* type;
	bool typeFirst;
};
constexpr Variant kVariants[] = {
	{ "SimpleNpc", false },          // the game's crowd NPC: has its own walking
	{ "SimpleNpc", true },
	{ "SimpleNavCharacter", false },
	{ "SimpleObject", false },       // a still figure at worst
};
constexpr int kCount = static_cast<int>(sizeof(kVariants) / sizeof(kVariants[0]));

std::atomic<bool> g_request{ false };
int g_next = 0;
uint64_t g_obj = 0, g_ref = 0, g_lastMove = 0, g_lastAuto = 0;
int g_autoFails = 0;  // automatic figures the game did not make in this level: after 3 the NPC copy stays
bool g_auto = false;  // the figure is the partner's (made by itself), not an F9 one
std::string g_art;    // the look the figure was made with
constexpr uint64_t kNetDelayMs = 120, kTestDelayMs = 1000;  // as the copy and the animation (session)

std::string ArtFor(const coop::PartnerView& p, const coop::MeView& me) { return !p.look.empty() && !p.test ? p.look : me.look; }

void Hide(uint64_t obj) {
	Locator l{};
	Call(g_dc.setVisible, { obj, 0 });
	// Invisible alone left its collision standing there: no physics either (as the NPC copy's PutAway).
	if (const uint64_t none = Call(g_dc.newBoxedValue, { 7, 0 })) Call(g_dc.sendEvent, { Sid("unphysicalize"), obj, none });  // 7 = boxed symbol
	if (NpcLocator(obj, l)) {
		l.pos[1] -= 1000.0f;
		PlaceNpc(obj, l.pos, l.rot);
	}
}

bool Try(const coop::PartnerView& p, const coop::MeView& me, bool quiet) {
	if (!g_dc.spawnObject) {
		Log("probe: spawn-object not found in this game build");
		if (!quiet) menu::Notify("F9: spawn-object is not available", "F9: spawn-object недоступен");
		return false;
	}
	if (!me.inLevel || me.cutscene) {
		if (!quiet) menu::Notify("F9: only in a level, not in a cutscene", "F9: только на уровне и не в катсцене");
		return false;
	}
	const std::string art = ArtFor(p, me);
	if (art.empty()) {
		Log("probe: no look to use yet");
		if (!quiet) menu::Notify("F9: no look yet, try again in a few seconds", "F9: облика ещё нет, попробуйте через пару секунд");
		return false;
	}
	for (uint64_t* o : { &g_obj, &g_ref })
		if (*o) {
			Hide(*o);
			*o = 0;
		}
	// One press tries the ways one after another until one gives a figure (the last tried is in the log
	// if the game crashes). A way that worked is tried first next time.
	float pos[3] = { me.loc.pos[0] + 2.0f, me.loc.pos[1], me.loc.pos[2] };
	const uint64_t artSid = Sid(art.c_str());
	for (int k = 0; k < kCount; ++k) {
		const int n = (g_next + k) % kCount;
		const Variant& v = kVariants[n];
		const uint64_t frame = BoundFrame(pos, me.loc.rot), typeSid = Sid(v.type);
		Log("probe: try %d/%d: spawn-object %s %s (art %s)", n + 1, kCount, v.typeFirst ? v.type : art.c_str(),
			v.typeFirst ? art.c_str() : v.type, art.c_str());
		const uint64_t id = frame ? Call(g_dc.spawnObject, { v.typeFirst ? typeSid : artSid, v.typeFirst ? artSid : typeSid, frame, 0, 0 }) : 0;
		Locator at{};
		const bool exists = id && (Call(g_dc.entityExists, { id }) & 1);
		const bool located = id && NpcLocator(id, at);
		Log("probe: result %016llX exists=%d locator=%d at (%.1f %.1f %.1f)", static_cast<unsigned long long>(id), exists, located,
			at.pos[0], at.pos[1], at.pos[2]);
		if (id && located) {
			g_obj = id;
			g_art = art;
			g_auto = quiet || p.connected || p.test;
			// A SimpleNpc stands in T-pose until it is told to do something: idle starts its animations.
			if (g_dc.simpleNpcIdle && v.type == kVariants[0].type) {
				Call(g_dc.simpleNpcIdle, { id });
				Log("probe: simple-npc-idle sent");
			}
			g_next = n;
			if (!quiet) menu::Notify("F9: the figure stands next to you and copies your movements", "F9: фигура стоит рядом и повторяет ваши движения");
			return true;
		}
	}
	if (!quiet) menu::Notify("F9: the game made no figure - send tlou-coop.log", "F9: игра не создала фигуру - пришлите tlou-coop.log");
	return false;
}

}  // namespace

void Request() { g_request = true; }

bool Active() { return g_obj != 0; }

void Tick(const coop::PartnerView& p, const coop::MeView& me, uint64_t now) {
	if (!me.inLevel) {  // gone with the level
		g_obj = g_ref = 0;
		g_auto = false;
		g_autoFails = 0;
	}
	if (g_request.exchange(false)) {
		if (g_obj && !(p.connected || p.test)) {  // F9 again: off
			Hide(g_obj);
			g_obj = 0;
			g_auto = false;
			Log("probe: F9 off - figure removed");
			menu::Notify("F9: figure removed", "F9: фигура убрана");
		} else {
			Try(p, me, false);
		}
	}
	// The partner (or the F10 test partner) is this figure: made by itself, the NPC copy only if the
	// game makes no figure here.
	const bool partner = (p.connected || p.test) && me.inLevel && !me.cutscene;
	const bool partnerGone = !(p.connected || p.test) && me.inLevel;
	// The partner left (or F10 off): their figure goes too, it must not start copying the own player.
	// The partner took another look (another hero): a new figure with it, the old one cannot play it.
	const std::string art = partner ? ArtFor(p, me) : std::string();
	if (g_obj && g_auto && (partnerGone || (!art.empty() && art != g_art))) {
		Log(partnerGone ? "probe: no partner any more - figure removed" : "probe: the partner's look changed (%s) - new figure", art.c_str());
		Hide(g_obj);
		g_obj = 0;
		g_auto = false;
		g_autoFails = 0;
		g_lastAuto = 0;
	}
	if (partner && !g_obj && g_autoFails < 3 && now - g_lastAuto >= 5000) {
		g_lastAuto = now;
		if (Try(p, me, true)) {
			g_autoFails = 0;
			menu::Notify("The partner's figure is here", "Фигура напарника на месте");
		} else if (++g_autoFails == 3) {
			Log("probe: no figure here - the NPC copy stays the partner");
		}
	}
	mirror::SetFigure(g_obj && !me.cutscene ? g_obj : 0, p.connected && me.inLevel && !me.cutscene, now);
	mirror::LogStats(now);
	if (!g_obj || me.cutscene) return;
	// F9 alone: the figure stands 1.5 m beside the player every frame and plays the player's own animation.
	if (!partner) {
		const float* q = me.loc.rot;  // the player's local x axis
		const float ax[3] = { 1 - 2 * (q[1] * q[1] + q[2] * q[2]), 2 * (q[0] * q[1] + q[2] * q[3]), 2 * (q[0] * q[2] - q[1] * q[3]) };
		const float at[3] = { me.loc.pos[0] + 1.5f * ax[0], me.loc.pos[1] + 1.5f * ax[1], me.loc.pos[2] + 1.5f * ax[2] };
		PlaceNpc(g_obj, at, me.loc.rot);
		return;
	}
	// With the partner: where the partner was a moment ago, every frame (the animation has the same delay).
	if (now - g_lastMove >= 500) {
		g_lastMove = now;
		Locator cur{};
		if (!NpcLocator(g_obj, cur)) {
			Log("probe: the figure is gone");
			g_auto = false;
			g_obj = 0;
			return;
		}
	}
	coop::Loc to;
	if (coop::PartnerAt(now, p.connected ? kNetDelayMs : kTestDelayMs, to)) PlaceNpc(g_obj, to.pos, to.rot);
}

}  // namespace probe
