#pragma once
// Wire format between the two mods and the lobby code. No game or Steam dependencies (unit tested).
#include <cstdint>
#include <string>

namespace net {

constexpr uint32_t kMagic = 0x32434F54;  // "TOC2"
constexpr uint8_t kProtocol = 5;          // old tlou-together used 1..3

enum Type : uint8_t {
	kHello = 1,    // looking for / answering the partner: name, mod version, lobby secret
	kPose = 2,     // ~30/s: position, rotation, stance flags, weapon, look, aux=aimPitch
	kBye = 3,      // leaving
	kEnemy = 4,    // reliable: an enemy was hurt (value = new health) or killed (kFlagDead)
	kDeath = 5,    // reliable: my player died
	kState = 6,    // 4/s and on change: chapter, in game, cutscene
	kPing = 7,
	kPong = 8,
	kNpcPos = 9,   // 5/s from host: buddy/enemy position (target = npc, pos, rot)
	kObject = 10,  // reliable: moved plank/ladder (target = object, pos, rot)
	kDoor = 11,    // reliable: opened door (target = door sid)
	kThrow = 12,   // reliable: threw projectile (target = item, pos = from, rot[0..2] = to)
	kDifficulty = 13, // host -> guest: game difficulty (aux)
	kAnim = 14,       // ~30/s, variable length (AnimHeader + list): the player's animation command list
};

enum Flag : uint16_t {
	kFlagDead = 1 << 0,       // kEnemy
	kFlagFiring = 1 << 1,     // kPose
	kFlagCrouch = 1 << 2,     // kPose
	kFlagAim = 1 << 3,        // kPose
	kFlagFlashlight = 1 << 4, // kPose
	kFlagInGame = 1 << 5,     // kState/kPose: the sender is in a level (not menu/loading)
	kFlagCutscene = 1 << 6,   // kState/kPose: a cutscene is playing for the sender
	kFlagHealing = 1 << 7,    // kPose: player is using a medkit
};

#pragma pack(push, 1)
struct Packet {
	uint32_t magic = kMagic;
	uint8_t protocol = kProtocol;
	uint8_t type = 0;
	uint16_t flags = 0;
	uint32_t seq = 0;
	uint32_t modVersion = 0;
	uint32_t senderMs = 0;                       // sender's clock, smooths network jitter
	uint64_t chapterNode = 0, chapterTask = 0;   // sender's place in the story (0 = unknown)
	float pos[3]{};
	float rot[4]{};
	uint64_t target = 0;  // kEnemy: enemy id; kPose: weapon; kHello: lobby secret; kPing/kPong: time
	float value = 0;      // kEnemy: health after the hit
	uint32_t aux = 0;
	char text[48]{};      // kHello: name; kPose: look (art name)
};
#pragma pack(pop)
static_assert(sizeof(Packet) == 128);

// Our packet of our protocol (true), anything else (false). otherProtocol: ours but another version.
bool Valid(const void* data, int len, bool* otherProtocol = nullptr);

// ---- animation ---------------------------------------------------------------------------------
// The game's animation command list of one frame, with clips as names (see coop/mirror.cpp).
// Command word = (size in dwords << 16) | opcode. On the wire a clip is 7 dwords:
// {op|7<<16, skeleton id, name lo, name hi, pose slot, phase, engine d1}.
#pragma pack(push, 1)
struct AnimHeader {
	uint32_t magic = kMagic;
	uint8_t protocol = kProtocol;
	uint8_t type = kAnim;
	uint16_t count = 0;    // dwords after the header
	uint32_t seq = 0;
	uint32_t senderMs = 0;
};
#pragma pack(pop)
static_assert(sizeof(AnimHeader) == 16);
constexpr uint32_t kMaxAnimDwords = 768;
constexpr uint32_t kMaxPoseSlots = 64;

bool ValidAnimMessage(const void* data, int len);  // header + whole list of the size it says
// A list that is safe to hand to the game: one header first with 1..64 pose slots, one terminator last,
// only known commands of their sizes, every pose slot index below the header's count.
bool AnimWireValid(const uint32_t* w, uint32_t n);

void SetText(Packet& p, const std::string& s);
std::string GetText(const Packet& p);

// ---- lobby code ------------------------------------------------------------------------------
// Steam lobby id (low 32 bits) + 20-bit host secret, Crockford base32: "0D7C-RFW-K3P9".
// Only someone with the whole code (or a Steam friend of the host) is let in.
struct LobbyKey {
	uint64_t lobby = 0;
	uint32_t secret = 0;
};
std::string LobbyCode(const LobbyKey& key);
LobbyKey LobbyFromCode(const std::string& text);  // lobby == 0: not a code
bool Admit(uint32_t mySecret, uint64_t helloSecret, bool isFriend);

}  // namespace net
