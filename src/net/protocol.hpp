#pragma once
// Wire format between the two mods and the lobby code. No game or Steam dependencies (unit tested).
// A message type is added here only together with the feature that uses it.
#include <cstdint>
#include <string>

namespace net {

constexpr uint32_t kMagic = 0x33434F54;  // "TOC3"
constexpr uint8_t kProtocol = 2;
// Older mods on the same Steam channel: recognised and reported as "another version", never parsed.
constexpr uint32_t kMagicV2 = 0x32434F54, kMagicOld = 0x4F433154;  // "TOC2" (tlou-coop 1.x), "T1CO" (tlou-together 0.x)

enum Type : uint8_t {
	kHello = 1,  // looking for / answering the partner: name, mod version, lobby secret
	kBye = 2,    // leaving
	kPing = 3,
	kPong = 4,
	kState = 5,  // 20/s: chapter, flags (in level, cutscene), text = hero name
};

enum Flag : uint16_t {
	kFlagInLevel = 1 << 0,   // kState: the sender has a player (not menu/loading)
	kFlagCutscene = 1 << 1,  // kState: a cutscene is playing for the sender
};

#pragma pack(push, 1)
struct Packet {
	uint32_t magic = kMagic;
	uint8_t protocol = kProtocol;
	uint8_t type = 0;
	uint16_t flags = 0;
	uint32_t seq = 0;
	uint32_t modVersion = 0;
	uint32_t senderMs = 0;                       // sender's clock
	uint64_t chapterNode = 0, chapterTask = 0;   // sender's place in the story (0 = unknown)
	float pos[3]{};
	float rot[4]{};
	uint64_t target = 0;  // kHello: lobby secret; kPing/kPong: time
	float value = 0;
	uint32_t aux = 0;     // kHello: 1 = an answer while connected
	char text[48]{};      // kHello: name; kState: hero
};
#pragma pack(pop)
static_assert(sizeof(Packet) == 128);

// Our packet of our protocol (true), anything else (false). otherProtocol: another version of the mod.
bool Valid(const void* data, int len, bool* otherProtocol = nullptr);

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
