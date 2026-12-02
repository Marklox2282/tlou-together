#include "net/protocol.hpp"

#include <cctype>
#include <cstring>

namespace net {

bool Valid(const void* data, int len, bool* otherProtocol) {
	if (otherProtocol) *otherProtocol = false;
	uint32_t magic = 0;
	if (!data || len < 5) return false;
	memcpy(&magic, data, 4);
	// Old tlou-together ("T1CO") counts as "another version" too: tell the player instead of silence.
	if (magic != kMagic && magic != 0x4F433154) return false;
	if (magic != kMagic || static_cast<const uint8_t*>(data)[4] != kProtocol || len != static_cast<int>(sizeof(Packet))) {
		if (otherProtocol) *otherProtocol = true;
		return false;
	}
	return true;
}

void SetText(Packet& p, const std::string& s) {
	memset(p.text, 0, sizeof(p.text));
	memcpy(p.text, s.data(), s.size() < sizeof(p.text) ? s.size() : sizeof(p.text) - 1);
}

std::string GetText(const Packet& p) {
	char buf[sizeof(p.text) + 1]{};
	memcpy(buf, p.text, sizeof(p.text));
	return buf;
}

namespace {
constexpr uint64_t kLobbyHigh = 0x0186000000000000ull;  // Steam lobby ids: 0x0186 in the top 16 bits
constexpr char kAlphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
}  // namespace

std::string LobbyCode(const LobbyKey& key) {
	if ((key.lobby & 0xFFFFFFFF00000000ull) != kLobbyHigh) return {};
	uint64_t v = ((key.lobby & 0xFFFFFFFFull) << 20) | (key.secret & 0xFFFFF);
	char c[11];
	for (int i = 10; i >= 0; --i, v >>= 5) c[i] = kAlphabet[v & 31];
	return std::string(c, 4) + "-" + std::string(c + 4, 3) + "-" + std::string(c + 7, 4);
}

LobbyKey LobbyFromCode(const std::string& text) {
	uint64_t v = 0;
	int n = 0;
	for (char ch : text) {
		ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
		if (ch == 'O') ch = '0';
		if (ch == 'I' || ch == 'L') ch = '1';
		const char* p = ch ? strchr(kAlphabet, ch) : nullptr;
		if (!p) {
			if (ch == '-' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
			return {};
		}
		v = (v << 5) | static_cast<uint64_t>(p - kAlphabet);
		if (++n > 11) return {};
	}
	if (n != 11) return {};
	const uint64_t lobby = v >> 20;
	if (!lobby || lobby > 0xFFFFFFFFull) return {};
	return { kLobbyHigh | lobby, static_cast<uint32_t>(v & 0xFFFFF) };
}

bool Admit(uint32_t mySecret, uint64_t helloSecret, bool isFriend) {
	return isFriend || (mySecret && helloSecret == mySecret);
}

}  // namespace net
