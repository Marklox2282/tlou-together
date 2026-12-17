#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "game/engine.hpp"
#include "log.hpp"

namespace engine {

uintptr_t g_base = 0;
Natives g_dc{};

namespace {

constexpr uintptr_t kPlayerHandleRva = 0x5ECAA80;  // read by get-player-health
constexpr uintptr_t kProcessIdOffset = 0x98;
constexpr uintptr_t kLocatorOffset = 0x1B0;        // object: pos xyz(w), then quat
constexpr uint64_t kBoxedBoundFrame = 18;

const IMAGE_NT_HEADERS64* Nt() {
	const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_base);
	return reinterpret_cast<const IMAGE_NT_HEADERS64*>(g_base + dos->e_lfanew);
}

struct Span { uintptr_t begin = 0, end = 0; };

Span Section(const char* name) {
	const auto* nt = Nt();
	const auto* s = IMAGE_FIRST_SECTION(nt);
	for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
		if (!strncmp(reinterpret_cast<const char*>(s[i].Name), name, 8))
			return { g_base + s[i].VirtualAddress, g_base + s[i].VirtualAddress + s[i].SizeOfRawData };
	return {};
}

// Static native records: { object*, name hash, next }, function pointer at object+8.
NativeFn FindNative(const char* name) {
	static const Span data = Section(".data"), text = Section(".text");
	const uint64_t sid = Sid(name);
	for (uintptr_t p = data.begin + 8; p + 8 <= data.end; p += 8) {
		if (*reinterpret_cast<const uint64_t*>(p) != sid) continue;
		const uintptr_t object = ReadPtr(p - 8), fn = object ? ReadPtr(object + 8) : 0;
		if (fn >= text.begin && fn < text.end) return reinterpret_cast<NativeFn>(fn);
	}
	return nullptr;
}

// ---- guarded reads ---------------------------------------------------------------------------
// __try around reads broke exception handling on the engine's fiber threads, and ReadProcessMemory
// per field hung the game: the address range is checked with VirtualQuery instead, regions cached
// for 1 s (freed memory must not stay "readable" for long). The game image itself never unloads.
struct Region { uintptr_t begin, end; ULONGLONG at; };
constexpr ULONGLONG kRegionTtlMs = 1000;
Region g_regions[256];
unsigned g_nextRegion = 0;
SRWLOCK g_regionLock = SRWLOCK_INIT;
uintptr_t g_imageEnd = 0;

bool ReadableProtect(DWORD p) {
	if (p & (PAGE_GUARD | PAGE_NOACCESS)) return false;
	return (p & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

bool Readable(uintptr_t begin, uintptr_t end) {
	if (!g_imageEnd && g_base) g_imageEnd = g_base + Nt()->OptionalHeader.SizeOfImage;
	if (g_base && begin >= g_base && end <= g_imageEnd) return true;
	const ULONGLONG now = GetTickCount64();
	for (uintptr_t p = begin; p < end;) {
		bool cached = false;
		AcquireSRWLockShared(&g_regionLock);
		for (const Region& r : g_regions)
			if (r.at && p >= r.begin && p < r.end && now - r.at < kRegionTtlMs) {
				p = r.end;
				cached = true;
				break;
			}
		ReleaseSRWLockShared(&g_regionLock);
		if (cached) continue;
		MEMORY_BASIC_INFORMATION mbi{};
		if (!VirtualQuery(reinterpret_cast<const void*>(p), &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || !ReadableProtect(mbi.Protect))
			return false;
		const uintptr_t rb = reinterpret_cast<uintptr_t>(mbi.BaseAddress), re = rb + mbi.RegionSize;
		AcquireSRWLockExclusive(&g_regionLock);
		g_regions[g_nextRegion++ % 256] = { rb, re, now ? now : 1 };
		ReleaseSRWLockExclusive(&g_regionLock);
		p = re;
	}
	return true;
}

uintptr_t Player() {
	struct { uintptr_t entry; uint32_t id; } handle{};
	uint32_t id = 0;
	if (!Read(g_base + kPlayerHandleRva, handle) || !handle.entry || !handle.id) return 0;
	const uintptr_t object = ReadPtr(handle.entry + 8);
	return object && Read(object + kProcessIdOffset, id) && id == handle.id ? object : 0;
}

}  // namespace

uintptr_t PlayerObject() { return Player(); }
uintptr_t PlayerHandleEntry() { return ReadPtr(g_base + kPlayerHandleRva); }

bool SafeCopy(void* dst, uintptr_t src, size_t n) {
	if (src < 0x10000 || src + n < src || src + n > 0x7FFFFFFFFFFFull || !Readable(src, src + n)) return false;
	memcpy(dst, reinterpret_cast<const void*>(src), n);
	return true;
}

uintptr_t ReadPtr(uintptr_t a) {
	uintptr_t v = 0;
	return Read(a, v) && v >= 0x10000 && v <= 0x7FFFFFFFFFFFull ? v : 0;
}

std::string ReadName(uintptr_t p) {
	char buf[96]{};
	size_t n = 0;
	while (n + 1 < sizeof(buf)) {  // chunks up to the page end: byte-by-byte was slow
		const size_t chunk = (std::min)(sizeof(buf) - 1 - n, static_cast<size_t>(0x1000 - ((p + n) & 0xFFF)));
		if (!SafeCopy(buf + n, p + n, chunk)) break;
		if (const void* z = memchr(buf + n, 0, chunk)) {
			n += static_cast<const char*>(z) - (buf + n);
			break;
		}
		n += chunk;
	}
	buf[n] = 0;
	return buf;
}

uint32_t BuildTimestamp() { return Nt()->FileHeader.TimeDateStamp; }

bool InitNatives() {
	const std::pair<NativeFn*, const char*> required[] = {
		{ &g_dc.allocVector, "alloc-vector" }, { &g_dc.allocQuat, "alloc-quat" }, { &g_dc.allocBoundFrame, "alloc-bound-frame" },
		{ &g_dc.allocColor, "alloc-color" }, { &g_dc.newBoxedValue, "new-boxed-value" }, { &g_dc.sendEvent, "send-event" },
		{ &g_dc.spawnWithLook, "spawn-entity-at-with-look" }, { &g_dc.entityExists, "entity-exists?" },
		{ &g_dc.objectLocator, "get-object-locator" }, { &g_dc.moveTo, "npc-move-to" }, { &g_dc.teleportNpc, "npc-teleport-to" },
		{ &g_dc.setVisible, "set-visible" }, { &g_dc.scriptMode, "npc-set-script-mode" }, { &g_dc.setIgnore, "npc-set-ignore" },
		{ &g_dc.setBlind, "npc-set-blind" }, { &g_dc.setDeaf, "npc-set-deaf" }, { &g_dc.hitReactions, "npc-enable-hit-reactions" },
		{ &g_dc.stun, "npc-enable-stun" }, { &g_dc.dodges, "npc-enable-dodges" }, { &g_dc.setUnshootable, "set-is-unshootable" },
		{ &g_dc.getFaction, "npc-get-faction-id" }, { &g_dc.setFaction, "set-object-faction" },
		{ &g_dc.setDemeanor, "npc-set-demeanor" }, { &g_dc.weaponUp, "npc-weapon-up" }, { &g_dc.weaponDown, "npc-weapon-down" },
		{ &g_dc.highlight, "character-highlight" }, { &g_dc.npcWeapon, "npc-get-weapon" }, { &g_dc.giveWeapon, "npc-give-weapon" },
		{ &g_dc.destroyWeapon, "npc-destroy-weapon" }, { &g_dc.fireWeapon, "npc-fire-weapon" },
		{ &g_dc.darrayCount, "darray-count" }, { &g_dc.darrayAt, "darray-at" }, { &g_dc.getHealth, "get-object-health" },
		{ &g_dc.setHealth, "set-object-health" }, { &g_dc.isDead, "character-is-dead?" }, { &g_dc.npcDie, "npc-die" },
		{ &g_dc.taskNode, "task-get-current-node-id" }, { &g_dc.taskSubnode, "task-get-current-subnode-id" },
		{ &g_dc.taskPlay, "task-play-debug!" }, { &g_dc.artGroup, "get-art-group" },
		{ &g_dc.playerHealth, "get-player-health" }, { &g_dc.playerWeapon, "get-player-weapon-id" },
		{ &g_dc.isFiring, "player-is-firing?" }, { &g_dc.isCrouched, "player-is-crouched?" }, { &g_dc.isAiming, "player-is-aiming?" },
		{ &g_dc.cameraLocator, "camera-locator" }, { &g_dc.hudMessage, "hud-show-cipher-message" },
	};
	for (const auto& [slot, name] : required)
		if (!(*slot = FindNative(name))) {
			Log("natives: %s not found", name);
			return false;
		}
	const std::pair<NativeFn*, const char*> optional[] = {
		{ &g_dc.setObjectLocator, "set-object-locator" }, { &g_dc.totalAmmo, "get-total-ammo" },
		{ &g_dc.cinematicPlaying, "cinematic-playing?" }, { &g_dc.moviePlaying, "cinematic-transition-movie-playing?" },
		{ &g_dc.flashlightOn, "player-flashlight-on?" }, { &g_dc.setPropFlashlight, "set-prop-flashlight-on-off" },
		{ &g_dc.playSound, "play-sound" }, { &g_dc.aimAtPoint, "npc-aim-at-point" },
		{ &g_dc.clearAimAt, "npc-clear-aim-at" }, { &g_dc.throwProjectile, "throw-projectile" },
		{ &g_dc.healProgress, "player-get-heal-progress" }, { &g_dc.gesture, "gesture_" },
		{ &g_dc.gestureParams, "alloc-gesture-play-params" }, { &g_dc.getDifficulty, "get-difficulty" },
		{ &g_dc.setDifficulty, "set-difficulty" }, { &g_dc.spawnObject, "spawn-object" }, { &g_dc.simpleNpcIdle, "simple-npc-idle" },
	};
	for (const auto& [slot, name] : optional)
		if (!(*slot = FindNative(name))) Log("natives: %s not found (optional)", name);
	return true;
}

uint64_t F(float v) {
	uint32_t bits;
	memcpy(&bits, &v, 4);
	return bits;
}

float AsFloat(uint64_t bits) {
	const uint32_t b = static_cast<uint32_t>(bits);
	float f;
	memcpy(&f, &b, 4);
	return f;
}

uint64_t Call(NativeFn fn, std::initializer_list<uint64_t> args) {
	if (!fn) return 0;
	uint64_t argv[16]{}, ret[8]{};
	int argc = 0;
	for (uint64_t a : args) argv[argc++] = a;
	fn(ret, argc, argv, 0);
	return ret[0];
}

bool PlayerAnim(AnimNow& out) {
	const uintptr_t p = Player();
	const uintptr_t ac = p ? ReadPtr(p + 0x238) : 0, layers = ac ? ReadPtr(ac + 0x28) : 0;
	if (!layers) return false;
	uintptr_t base = 0;
	for (int i = 0; i < 16 && !base; ++i) {
		uint64_t name = 0;
		if (!Read(layers + i * 0x20, name) || !name) break;
		if (name == Sid("base")) base = ReadPtr(layers + i * 0x20 + 8);
	}
	const uintptr_t inst = base ? ReadPtr(base + 0x120) : 0;
	return inst && Read(inst + 0x68, out.state) && Read(inst + 0x108, out.anim) && Read(inst + 0x19C, out.phase) &&
		out.anim && std::isfinite(out.phase);
}

bool PlayerLocator(Locator& l) {
	const uintptr_t p = Player();
	return p && Read(p + kLocatorOffset, l) && std::isfinite(l.pos[0]) && std::isfinite(l.pos[1]) && std::isfinite(l.pos[2]);
}

bool InLevel() { return Player() != 0; }

// get-object-locator returns a copy of the object's bound frame (0x50 bytes) in frame memory;
// {pos, quat} is at +0x30. The game gave the pointer: read directly.
bool NpcLocator(uint64_t npc, Locator& out) {
	if (!npc) return false;
	const uint64_t p = Call(g_dc.objectLocator, { npc });
	if (p < 0x10000) return false;
	memcpy(&out, reinterpret_cast<const void*>(p + 0x30), sizeof(out));
	return std::isfinite(out.pos[0]) && std::isfinite(out.pos[1]) && std::isfinite(out.pos[2]);
}

uint64_t BoundFrame(const float pos[3], const float rot[4]) {
	const uint64_t v = Call(g_dc.allocVector, { F(pos[0]), F(pos[1]), F(pos[2]), F(1.0f), 0 });
	const uint64_t q = Call(g_dc.allocQuat, { F(rot[0]), F(rot[1]), F(rot[2]), F(rot[3]), 0 });
	return v && q ? Call(g_dc.allocBoundFrame, { v, q, 0, 0, 0 }) : 0;
}

void PlaceNpc(uint64_t npc, const float pos[3], const float rot[4]) {
	if (!npc) return;
	if (const uint64_t frame = BoundFrame(pos, rot)) Call(g_dc.setObjectLocator ? g_dc.setObjectLocator : g_dc.teleportNpc, { npc, frame });
}

bool TeleportPlayer(const float pos[3], const float rot[4]) {
	const uint64_t frame = BoundFrame(pos, rot);
	const uint64_t boxed = frame ? Call(g_dc.newBoxedValue, { kBoxedBoundFrame, frame }) : 0;
	if (boxed) Call(g_dc.sendEvent, { Sid("teleport-player"), Sid("player"), boxed });
	return boxed != 0;
}

CameraView CurrentView() {
	CameraView v{};
	const uint64_t p = Call(g_dc.cameraLocator, { 0 });
	v.ok = p && Read(p, v.cam) && std::isfinite(v.cam.pos[0]) && std::isfinite(v.cam.rot[3]);
	const float* q = v.cam.rot;  // (0,0,1) rotated by the camera quaternion
	v.fwd[0] = 2.0f * (q[0] * q[2] + q[3] * q[1]);
	v.fwd[1] = 2.0f * (q[1] * q[2] - q[3] * q[0]);
	v.fwd[2] = 1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]);
	return v;
}

bool Seen(const CameraView& v, const float p[3], float maxDist) {
	if (!v.ok) return true;
	const float d[3] = { p[0] - v.cam.pos[0], p[1] - v.cam.pos[1], p[2] - v.cam.pos[2] };
	const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	if (len > maxDist) return false;
	if (len < 2.0f) return true;
	return (d[0] * v.fwd[0] + d[1] * v.fwd[1] + d[2] * v.fwd[2]) > len * 0.34f;  // cos 70
}

Chapter CurrentChapter() { return { Call(g_dc.taskNode, {}), Call(g_dc.taskSubnode, {}) }; }

bool InCutscene() {
	if (g_dc.cinematicPlaying && (Call(g_dc.cinematicPlaying, {}) & 1)) return true;
	return g_dc.moviePlaying && (Call(g_dc.moviePlaying, { 0 }) & 1);
}

void PlayChapter(const Chapter& c) { Call(g_dc.taskPlay, { c.node, c.task, 0 }); }

int DarrayNames(const char* list, uint64_t* out, int max) {
	const uint64_t sid = Sid(list);
	const uint64_t n = (std::min)(Call(g_dc.darrayCount, { sid }), static_cast<uint64_t>(max));
	int got = 0;
	for (uint64_t i = 0; i < n; ++i) {
		uint64_t npc = 0;
		if (const uint64_t at = Call(g_dc.darrayAt, { sid, i }); at && Read(at, npc) && npc) out[got++] = npc;
	}
	return got;
}

void HudMessage(uint64_t textKey, float seconds) { Call(g_dc.hudMessage, { 0, textKey, F(seconds), 2, Sid("none"), F(0.5f) }); }

void PlaySfx(const char* name) {
	if (g_dc.playSound) Call(g_dc.playSound, { Sid(name), 0 });
}

}  // namespace engine
