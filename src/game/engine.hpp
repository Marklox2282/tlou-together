#pragma once
// Everything that knows the game's insides: addresses, guarded memory reads, the game's script
// functions ("natives"), the player, bound frames, the story position.
// Addresses are for Steam build 18995818 only (PE timestamp kBuildTimestamp); found for
// tlou-together 0.x and confirmed in game there.
#include <cstdint>
#include <initializer_list>
#include <string>

namespace engine {

constexpr uint32_t kBuildTimestamp = 0x685BEBE1;
constexpr uintptr_t kFrameTickRva = 0x11D45C7;    // end of frame (++frameCounter), main thread
// Inside the wrapper the script interpreter calls every native through: a script context, between
// natives (spawning outside a script context crashed; calling from inside another native hung).
constexpr uintptr_t kScriptInvokeRva = 0x208BC36;

extern uintptr_t g_base;

uint32_t BuildTimestamp();

// ---- memory: a bad address gives false, never a crash (VirtualQuery, cached) ----------------
bool SafeCopy(void* dst, uintptr_t src, size_t n);
template <typename T>
bool Read(uintptr_t address, T& out) { return SafeCopy(&out, address, sizeof(T)); }
uintptr_t ReadPtr(uintptr_t a);
std::string ReadName(uintptr_t p);  // C string, max 95 chars

// StringId64: FNV-1a 64 of the name, as the game hashes symbols.
constexpr uint64_t Sid(const char* s) {
	uint64_t h = 0xCBF29CE484222325;
	while (*s) h = (h ^ static_cast<uint8_t>(*s++)) * 0x100000001B3;
	return h;
}

// ---- natives: fn(ret*, argc, argv*, 0), 8-byte slots, floats in the low 32 bits -------------
// Only from a script context (the script hook).
using NativeFn = void (*)(uint64_t* ret, int argc, const uint64_t* argv, uint64_t unused);

struct Natives {
	// required
	NativeFn allocVector, allocQuat, allocBoundFrame, allocColor, newBoxedValue, sendEvent;
	NativeFn spawnWithLook, entityExists, objectLocator, moveTo, teleportNpc, setVisible;
	NativeFn scriptMode, setIgnore, setBlind, setDeaf, hitReactions, stun, dodges, setUnshootable;
	NativeFn getFaction, setFaction, setDemeanor, weaponUp, weaponDown, highlight;
	NativeFn npcWeapon, giveWeapon, destroyWeapon, fireWeapon;
	NativeFn darrayCount, darrayAt, getHealth, setHealth, isDead, npcDie;
	NativeFn taskNode, taskSubnode, taskPlay, artGroup;
	NativeFn playerHealth, playerWeapon, isFiring, isCrouched, isAiming, cameraLocator, hudMessage;
	// optional (nullptr if missing)
	NativeFn setObjectLocator, totalAmmo, cinematicPlaying, moviePlaying, flashlightOn, setPropFlashlight, playSound;
	NativeFn aimAtPoint, clearAimAt, throwProjectile, healProgress, gesture, gestureParams, getDifficulty, setDifficulty, spawnObject, simpleNpcIdle;
};
extern Natives g_dc;
bool InitNatives();  // false if a required one is missing

uint64_t F(float v);
float AsFloat(uint64_t bits);
uint64_t Call(NativeFn fn, std::initializer_list<uint64_t> args);

// ---- objects ---------------------------------------------------------------------------------
struct Locator { float pos[4], rot[4]; };  // position xyz(w), quaternion xyzw

bool PlayerLocator(Locator& l);
// The player's body animation right now (memory read, any thread), found live in build 685BEBE1:
// player +0x238 AnimControl, +0x28 layer table {sid name, layer*, ..} x16, layer "base" +0x120 current
// state instance: +0x68 state sid (s_motion-match-locomotion...), +0x108 anim sid, +0x19C phase 0..1.
struct AnimNow { uint64_t state = 0, anim = 0; float phase = 0.0f; };
bool PlayerAnim(AnimNow& out);   // no script context needed (memory read)
uintptr_t PlayerObject();       // the player's game object (0 = none), memory read
uintptr_t PlayerHandleEntry();  // its entry in the game's object table (other objects sit around it)
bool InLevel();                   // the player exists (not menu/loading)
bool NpcLocator(uint64_t npc, Locator& out);  // script context
uint64_t BoundFrame(const float pos[3], const float rot[4]);  // script context, frame memory
// Put an NPC there: set-object-locator (npc-teleport-to sometimes crashed inside its state machine).
void PlaceNpc(uint64_t npc, const float pos[3], const float rot[4]);
// Teleport the player (the "teleport-player" event with a boxed bound frame, as in TLOU2-Coop).
bool TeleportPlayer(const float pos[3], const float rot[4]);

struct CameraView { bool ok; Locator cam; float fwd[3]; };
CameraView CurrentView();  // script context
// Is the point on screen: closer than maxDist and within ~70 degrees of the view. No camera: yes.
bool Seen(const CameraView& v, const float p[3], float maxDist = 25.0f);

// ---- story -----------------------------------------------------------------------------------
struct Chapter {
	uint64_t node = 0, task = 0;
	bool operator==(const Chapter&) const = default;
	explicit operator bool() const { return node && task; }
};
Chapter CurrentChapter();             // script context
bool InCutscene();                    // script context
void PlayChapter(const Chapter& c);   // task-play-debug!: load that chapter/checkpoint

// ---- lists the game's scripts keep -------------------------------------------------------------
// Names (sids) in a darray symbol: 'all-enemy-npcs, 'all-buddy-npcs. Script context.
int DarrayNames(const char* list, uint64_t* out, int max);

// ---- HUD message -----------------------------------------------------------------------------
// Shows the text of key `textKey` (the menu's text hook answers it). Main thread, script context.
void HudMessage(uint64_t textKey, float seconds);
void PlaySfx(const char* name);

}  // namespace engine
