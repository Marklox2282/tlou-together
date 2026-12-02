#include "coop/probe.hpp"

#include <atomic>
#include <string>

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
uint64_t g_obj = 0, g_ref = 0, g_lastMove = 0, g_lastAnim = 0, g_lastAnimLog = 0;
constexpr uint64_t kBoxedSymbol = 7;

// Experiment: the figure plays the own player's current body animation (test copy, F10).
void MirrorAnim(uint64_t now) {
	AnimNow a;
	if (!PlayerAnim(a)) return;
	if (a.anim == g_lastAnim) return;
	g_lastAnim = a.anim;
	if (now - g_lastAnimLog > 300) {
		g_lastAnimLog = now;
		Log("probe: my anim %016llX state %016llX phase %.2f -> play-animation on the figure",
			static_cast<unsigned long long>(a.anim), static_cast<unsigned long long>(a.state), a.phase);
	}
	if (const uint64_t boxed = Call(g_dc.newBoxedValue, { kBoxedSymbol, a.anim }))
		Call(g_dc.sendEvent, { Sid("play-animation"), g_obj, boxed });
}

void Hide(uint64_t obj) {
	Locator l{};
	Call(g_dc.setVisible, { obj, 0 });
	if (NpcLocator(obj, l)) {
		l.pos[1] -= 1000.0f;
		PlaceNpc(obj, l.pos, l.rot);
	}
}

void Try(const coop::PartnerView& p, const coop::MeView& me) {
	if (!g_dc.spawnObject) {
		Log("probe: spawn-object not found in this game build");
		menu::Notify("F9: spawn-object is not available", "F9: spawn-object недоступен");
		return;
	}
	if (!me.inLevel || me.cutscene) {
		menu::Notify("F9: only in a level, not in a cutscene", "F9: только на уровне и не в катсцене");
		return;
	}
	const std::string art = !p.look.empty() && !p.test ? p.look : me.look;
	if (art.empty()) {
		Log("probe: no look to use yet");
		menu::Notify("F9: no look yet, try again in a few seconds", "F9: облика ещё нет, попробуйте через пару секунд");
		return;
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
			g_lastAnim = 0;
			// A SimpleNpc stands in T-pose until it is told to do something: idle starts its animations.
			if (g_dc.simpleNpcIdle && v.type == kVariants[0].type) {
				Call(g_dc.simpleNpcIdle, { id });
				Log("probe: simple-npc-idle sent");
			}
			g_next = n;
			// For comparison: the same kind of figure with an ordinary resident's look, 2 m on the other side
			// and left standing. If it moves and Joel stays in T-pose, Joel's animations are what is missing.
			const std::string hero = looks::HeroName(art);
			const std::string ref = spawners::ArtWithPrefix(looks::IsFemaleHero(hero) ? "survivor-f-" : "survivor-m-");
			if (!ref.empty()) {
				float refPos[3] = { me.loc.pos[0] - 2.0f, me.loc.pos[1], me.loc.pos[2] };
				const uint64_t refSid = Sid(ref.c_str());
				const uint64_t refFrame = BoundFrame(refPos, me.loc.rot);
				const uint64_t r = refFrame ? Call(g_dc.spawnObject, { v.typeFirst ? typeSid : refSid, v.typeFirst ? refSid : typeSid, refFrame, 0, 0 }) : 0;
				Locator rl{};
				if (r && NpcLocator(r, rl)) {
					g_ref = r;
					if (g_dc.simpleNpcIdle && v.type == kVariants[0].type) Call(g_dc.simpleNpcIdle, { r });
				}
				Log("probe: comparison figure %s: %016llX", ref.c_str(), static_cast<unsigned long long>(g_ref));
			}
			menu::Notify("F9: Joel is 2 m to the right, a resident 2 m to the left - which one is not in T-pose?",
				"F9: Джоэл в 2 м справа, житель в 2 м слева - кто из них не в T-позе?");
			return;
		}
	}
	menu::Notify("F9: the game made no figure - send tlou-coop.log", "F9: игра не создала фигуру - пришлите tlou-coop.log");
}

}  // namespace

void Request() { g_request = true; }

void Tick(const coop::PartnerView& p, const coop::MeView& me, uint64_t now) {
	if (!me.inLevel) g_obj = g_ref = 0;  // gone with the level
	if (g_request.exchange(false)) Try(p, me);
	if (g_obj && p.test && !me.cutscene) MirrorAnim(now);
	if (!g_obj || me.cutscene || now - g_lastMove < 100) return;
	g_lastMove = now;
	Locator cur{};
	if (!NpcLocator(g_obj, cur)) {
		Log("probe: the figure is gone");
		g_obj = 0;
		return;
	}
	coop::Loc to;
	if ((p.connected || p.test) && coop::PartnerAt(now, p.test && !p.connected ? 1000 : 120, to)) PlaceNpc(g_obj, to.pos, to.rot);
}

}  // namespace probe
