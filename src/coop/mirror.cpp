#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <cstring>
#include <vector>

#include <safetyhook.hpp>

#include "coop/mirror.hpp"
#include "game/engine.hpp"
#include "log.hpp"
#include "net/protocol.hpp"

using namespace engine;

namespace mirror {

namespace {

// AnimControl::CreateAnimCmds(ac, ?, list), build 685BEBE1. It writes {0x20003, slots} at buf[cursor],
// points list+0x10 at the slot count and clears list+0x18 (checked in its prologue).
constexpr uintptr_t kCreateAnimCmdsRva = 0x1EF4864;
// LookupAnimExact(out24, u32 skeleton id, u64 name id): out+0x10 = the clip (ArtItemAnim) or 0.
constexpr uintptr_t kLookupAnimExactRva = 0x1F5F6F8;
constexpr uintptr_t kListCursor = 0x0C, kListHeader = 0x10, kListMaxSlot = 0x18;
constexpr uintptr_t kObjName = 0xB8, kObjAnimControl = 0x238, kObjFgAnim = 0x240;
constexpr uintptr_t kFgSkeleton = 0x1B0, kSkelHierarchy = 0x50, kHierId = 0x04;
constexpr uintptr_t kAcFgAnim = 0x18;  // AnimControl -> FgAnimData (the same pointer as object+0x240, seen live)
constexpr uintptr_t kClipName = 0x18, kClipSkelId = 0x50, kClipData = 0x38;  // ArtItemAnim
constexpr uint32_t kMaxDwords = net::kMaxAnimDwords;
constexpr uint64_t kFreshMs = 500;  // an older list is not replayed: the figure keeps its own pose

// Command word = (size in dwords << 16) | opcode. The list is a graph of pose slots: every command
// is kept or replaced IN PLACE by one writing the same slot; producers are never deleted (TLOU2-Coop's
// rule - a consumer reading a slot nobody wrote is memory corruption).
enum : uint32_t {
	kHeader = 0x03, kTerm = 0x04, kClip = 0x07, kBlend = 0x08, kFeather = 0x09, kFlip = 0x0A, kMirror = 0x0B,
	kJointPose = 0x0C, kEmpty = 0x0D, kCopySlot = 0x0F, kPlugin = 0x19, kRetarget = 0x1A,
	kMarkLayer = 0x1B, kMarkSub = 0x1C, kMarkState = 0x1D, kRaw20 = 0x20, kRaw21 = 0x21, kRaw22 = 0x22,
};
constexpr uint32_t Cmd(uint32_t op, uint32_t size) { return (size << 16) | op; }

safetyhook::InlineHook g_hook;
std::atomic<uintptr_t> g_playerAc{ 0 }, g_figureAc{ 0 }, g_playerSkel{ 0 };

// The own list, ready for the wire (written by the animation thread, taken by the frame thread).
SRWLOCK g_txLock = SRWLOCK_INIT;
uint32_t g_tx[kMaxDwords];
uint32_t g_txLen = 0;
bool g_txNew = false;

// The list to play on the figure: the partner's, or in a solo test the own one (frame thread writes).
SRWLOCK g_rxLock = SRWLOCK_INIT;
uint32_t g_rx[kMaxDwords];
uint32_t g_rxLen = 0;
uint64_t g_rxStamp = 0;

std::atomic<long> g_captured{ 0 }, g_refused{ 0 }, g_received{ 0 }, g_badLists{ 0 }, g_replayed{ 0 }, g_stale{ 0 },
	g_otherRig{ 0 }, g_figureCalls{ 0 }, g_clips{ 0 }, g_missing{ 0 };
std::atomic<uint32_t> g_refusedOp{ 0 };
std::atomic<uint64_t> g_lastMissing{ 0 };

// The player's list (the game's form) -> the wire form, safe to play on another character of the same
// rig in this or the partner's game. Runs on the animation thread: only reads the game's own buffers.
bool Encode(const uint32_t* t, uint32_t n, uint32_t* out, uint32_t& outLen) {
	uint32_t o = 0;
	bool header = false, term = false;
	for (uint32_t i = 0; i < n && !term;) {
		const uint32_t op = t[i] & 0xFFFF, sz = t[i] >> 16;
		if (!sz || i + sz > n || o + sz + 2 > kMaxDwords) return false;
		switch (op) {
		case kHeader:
			if (header || o) return false;
			header = true;
			memcpy(out + o, t + i, sz * 4);
			o += sz;
			break;
		case kClip: {  // {op, d1, clip lo, clip hi, slot, phase} -> {op|7, skeleton, name lo, name hi, slot, phase, d1}
			if (sz != 6) return false;
			uintptr_t clip = 0;
			memcpy(&clip, t + i + 2, 8);
			const uint64_t name = clip ? *reinterpret_cast<const uint64_t*>(clip + kClipName) : 0;
			if (name) {
				out[o] = Cmd(kClip, 7);
				out[o + 1] = *reinterpret_cast<const uint32_t*>(clip + kClipSkelId);
				memcpy(out + o + 2, &name, 8);
				out[o + 4] = t[i + 4];
				out[o + 5] = t[i + 5];
				out[o + 6] = t[i + 1];
				o += 7;
			} else {
				out[o] = Cmd(kEmpty, 2);
				out[o + 1] = t[i + 4];
				o += 2;
			}
			break;
		}
		case kTerm:
			term = true;
			[[fallthrough]];
		case kBlend: case kFlip: case kMirror: case kEmpty: case kCopySlot:
			memcpy(out + o, t + i, sz * 4);
			o += sz;
			break;
		case kFeather:  // its mask pointers belong to the player's frame: a plain blend of the same slots
			if (sz < 6) return false;
			memcpy(out + o, t + i, 6 * 4);
			out[o] = Cmd(kBlend, 6);
			out[o + 4] = 1;
			o += 6;
			break;
		case kJointPose: case kRaw20: case kRaw21: case kRaw22:  // raw pointers: bind pose into the same slot
			out[o] = Cmd(kEmpty, 2);
			out[o + 1] = t[i + 1];
			o += 2;
			break;
		case kPlugin: case kMarkLayer: case kMarkSub: case kMarkState:  // IK edits / markers: left out
			break;
		default:  // kRetarget and anything unknown: not this frame
			g_refusedOp = op;
			return false;
		}
		i += sz;
	}
	if (!net::AnimWireValid(out, o)) return false;
	outLen = o;
	return true;
}

void Capture(uintptr_t list, uint32_t cursorIn) {
	const uint32_t* buf = *reinterpret_cast<uint32_t* const*>(list);
	const uint32_t cursorOut = *reinterpret_cast<const uint32_t*>(list + kListCursor);
	if (!buf || cursorOut <= cursorIn || cursorOut - cursorIn > kMaxDwords) return;
	uint32_t wire[kMaxDwords];
	uint32_t len = 0;
	if (!Encode(buf + cursorIn, cursorOut - cursorIn, wire, len)) {
		++g_refused;
		return;
	}
	AcquireSRWLockExclusive(&g_txLock);
	memcpy(g_tx, wire, len * 4);
	g_txLen = len;
	g_txNew = true;
	ReleaseSRWLockExclusive(&g_txLock);
	++g_captured;
}

uintptr_t LookupClip(uint32_t skel, uint64_t name, uint32_t hier) {
	struct Result { uint32_t type, pad; uint64_t sid; uintptr_t clip; } res{};
	using Fn = Result*(__fastcall*)(Result*, uint32_t, uint64_t);
	reinterpret_cast<Fn>(g_base + kLookupAnimExactRva)(&res, skel, name);
	// A clip whose data is not loaded (yet / any more) crashed the old mod: such a clip is not played.
	// Neither is a clip made for another skeleton (the partner on another hero): it reads joints the
	// figure does not have.
	const uintptr_t data = res.clip ? *reinterpret_cast<const uintptr_t*>(res.clip + kClipData) : 0;
	return data && *reinterpret_cast<const uint32_t*>(data + kHierId) == hier ? res.clip : 0;
}

// Writes the received list (clips looked up in this game now) as the figure's. Returns what
// CreateAnimCmds returns (the slot count's address; the caller reads it) or 0: the game builds its own.
uintptr_t Replay(uintptr_t list, uint32_t hier) {
	uint32_t* buf = *reinterpret_cast<uint32_t**>(list);
	const uint32_t cursorIn = *reinterpret_cast<const uint32_t*>(list + kListCursor);
	if (!buf) return 0;
	uint32_t* out = buf + cursorIn;
	uint32_t o = 0;
	long clips = 0, missing = 0;
	AcquireSRWLockShared(&g_rxLock);
	const bool fresh = g_rxLen && GetTickCount64() - g_rxStamp <= kFreshMs;
	for (uint32_t i = 0; fresh && i < g_rxLen;) {  // checked by AnimWireValid when it arrived
		const uint32_t* w = g_rx + i;
		const uint32_t op = w[0] & 0xFFFF, sz = w[0] >> 16;
		if (op == kClip) {
			uint64_t name = 0;
			memcpy(&name, w + 2, 8);
			++clips;
			if (const uintptr_t clip = LookupClip(w[1], name, hier)) {
				out[o] = Cmd(kClip, 6);
				out[o + 1] = w[6];
				memcpy(out + o + 2, &clip, 8);
				out[o + 4] = w[4];
				out[o + 5] = w[5];
				o += 6;
			} else {  // not in this game's memory: bind pose into the same slot (the engine's own choice)
				++missing;
				g_lastMissing.store(name, std::memory_order_relaxed);
				out[o] = Cmd(kEmpty, 2);
				out[o + 1] = w[4];
				o += 2;
			}
		} else {
			memcpy(out + o, w, sz * 4);
			o += sz;
		}
		i += sz;
	}
	ReleaseSRWLockShared(&g_rxLock);
	if (!o) {
		++g_stale;
		return 0;
	}
	*reinterpret_cast<uint32_t*>(list + kListCursor) = cursorIn + o;
	*reinterpret_cast<uintptr_t*>(list + kListHeader) = 0;
	*reinterpret_cast<uint32_t*>(list + kListMaxSlot) = 0;
	++g_replayed;
	g_clips += clips;
	g_missing += missing;
	return reinterpret_cast<uintptr_t>(out + 1);
}

// The skeleton of the character an AnimControl belongs to. In Part I CreateAnimCmds never reads its
// second argument (Part II passes the skeleton there), so the skeleton is read through the AnimControl.
uintptr_t SkeletonOf(uintptr_t ac) {
	const uintptr_t fg = *reinterpret_cast<const uintptr_t*>(ac + kAcFgAnim);
	return fg ? *reinterpret_cast<const uintptr_t*>(fg + kFgSkeleton) : 0;
}

// Animation threads. Engine memory is the engine's own buffers; the only call is the clip lookup.
uintptr_t __fastcall Hook_CreateAnimCmds(uintptr_t ac, uintptr_t ctx, uintptr_t list) {
	if (ac && list) {
		if (ac == g_figureAc.load(std::memory_order_acquire)) {
			++g_figureCalls;
			// The figure's object may have been moved in memory since the script thread looked: only a
			// character with the player's skeleton gets the list.
			const uintptr_t skel = SkeletonOf(ac);
			if (skel && skel == g_playerSkel.load(std::memory_order_relaxed)) {
				const uintptr_t hierObj = *reinterpret_cast<const uintptr_t*>(skel + kSkelHierarchy);
				const uint32_t hier = hierObj ? *reinterpret_cast<const uint32_t*>(hierObj + kHierId) : 0;
				if (const uintptr_t r = hier ? Replay(list, hier) : 0) return r;
			} else {
				++g_otherRig;
			}
		} else if (ac == g_playerAc.load(std::memory_order_acquire)) {
			g_playerSkel.store(SkeletonOf(ac), std::memory_order_relaxed);
			const uint32_t cursorIn = *reinterpret_cast<const uint32_t*>(list + kListCursor);
			const uintptr_t r = g_hook.call<uintptr_t>(ac, ctx, list);
			Capture(list, cursorIn);
			return r;
		}
	}
	return g_hook.call<uintptr_t>(ac, ctx, list);
}

uint32_t HierarchyId(uintptr_t obj) {
	const uintptr_t fg = ReadPtr(obj + kObjFgAnim), skel = fg ? ReadPtr(fg + kFgSkeleton) : 0;
	const uintptr_t hier = skel ? ReadPtr(skel + kSkelHierarchy) : 0;
	uint32_t id = 0;
	return hier && Read(hier + kHierId, id) ? id : 0;
}

uint64_t ReadQ(uintptr_t a) {
	uint64_t v = 0;
	return Read(a, v) ? v : 0;
}

// Objects made by spawn-object are not found by name lookup, but sit in the same table of
// {?, object} entries as the player. The game also moves objects in memory now and then, while the
// table entry stays: the entry is re-read first, the table window scanned at most 5 times a second.
uint64_t g_sid = 0, g_lastScan = 0;
uintptr_t g_obj = 0, g_slot = 0;
bool g_loggedRig = false;

uintptr_t FindFigure(uint64_t sid, uint64_t now) {
	if (sid != g_sid) {
		g_sid = sid;
		g_obj = g_slot = 0;
		g_lastScan = 0;
		g_loggedRig = false;
	}
	if (g_obj && ReadQ(g_obj + kObjName) == sid && ReadQ(g_obj + kObjAnimControl)) return g_obj;
	if (g_slot) {
		const uintptr_t moved = ReadQ(g_slot);
		if (moved && ReadQ(moved + kObjName) == sid && ReadQ(moved + kObjAnimControl)) return g_obj = moved;
	}
	if (now - g_lastScan < 200) return 0;
	g_lastScan = now;
	constexpr uintptr_t kWindow = 0x80000;
	const uintptr_t entry = PlayerHandleEntry(), player = PlayerObject();
	if (!entry || !player) return 0;
	static std::vector<uint64_t> table(kWindow * 2 / 8);
	if (!SafeCopy(table.data(), entry - kWindow, kWindow * 2)) return 0;
	for (size_t k = 1; k < table.size(); k += 2) {
		const uintptr_t obj = table[k];
		if (obj < 0x10000 || (obj >> 36) != (player >> 36) || (obj & 0xF)) continue;
		if (ReadQ(obj + kObjName) == sid && ReadQ(obj + kObjAnimControl)) {
			g_slot = entry - kWindow + k * 8;
			return g_obj = obj;
		}
	}
	return 0;
}

uint64_t g_lastStats = 0;

}  // namespace

bool Init() {
	if (!g_base || BuildTimestamp() != kBuildTimestamp) return false;
	auto res = safetyhook::InlineHook::create(reinterpret_cast<void*>(g_base + kCreateAnimCmdsRva),
		reinterpret_cast<void*>(&Hook_CreateAnimCmds));
	if (!res) {
		Log("mirror: CreateAnimCmds hook FAILED");
		return false;
	}
	g_hook = std::move(*res);
	Log("mirror: CreateAnimCmds hook ok");
	return true;
}

void SetFigure(uint64_t sid, bool capture, uint64_t now) {
	const uintptr_t player = sid || capture ? PlayerObject() : 0;
	const uintptr_t obj = player && sid ? FindFigure(sid, now) : 0;
	uintptr_t ac = 0;
	if (obj) {
		const uint32_t mine = HierarchyId(player), its = HierarchyId(obj);
		if (mine && mine == its) {
			ac = ReadPtr(obj + kObjAnimControl);
		} else if (!g_loggedRig) {
			g_loggedRig = true;
			Log("mirror: the figure has another skeleton (%08X, mine %08X) - not animated", its, mine);
		}
	}
	g_playerAc.store(player ? ReadPtr(player + kObjAnimControl) : 0, std::memory_order_release);
	g_figureAc.store(ac, std::memory_order_release);
	if (!sid) g_sid = 0;
}

bool TakeOwn(std::vector<uint32_t>& out) {
	AcquireSRWLockExclusive(&g_txLock);
	const bool fresh = g_txNew;
	if (fresh) out.assign(g_tx, g_tx + g_txLen);
	g_txNew = false;
	ReleaseSRWLockExclusive(&g_txLock);
	return fresh;
}

void SetRemote(const std::vector<uint32_t>& list) {
	if (!net::AnimWireValid(list.data(), static_cast<uint32_t>(list.size()))) {
		++g_badLists;
		return;
	}
	AcquireSRWLockExclusive(&g_rxLock);
	memcpy(g_rx, list.data(), list.size() * 4);
	g_rxLen = static_cast<uint32_t>(list.size());
	g_rxStamp = GetTickCount64();
	ReleaseSRWLockExclusive(&g_rxLock);
	++g_received;
}

void LogStats(uint64_t now) {
	if (now - g_lastStats < 5000) return;
	if (!g_figureAc.load() && !g_captured.load() && !g_received.load()) return;
	g_lastStats = now;
	Log("mirror: 5 s: own %ld taken / %ld refused (op %02X); lists in %ld (%ld bad); figure %ld calls, %ld played, "
		"%ld without a fresh list, %ld other skeleton; clips %ld, not found here %ld (last %016llX)",
		g_captured.exchange(0), g_refused.exchange(0), g_refusedOp.load(), g_received.exchange(0), g_badLists.exchange(0),
		g_figureCalls.exchange(0), g_replayed.exchange(0), g_stale.exchange(0), g_otherRig.exchange(0),
		g_clips.exchange(0), g_missing.exchange(0), static_cast<unsigned long long>(g_lastMissing.load()));
}

}  // namespace mirror
