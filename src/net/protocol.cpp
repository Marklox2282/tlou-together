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

bool ValidAnimMessage(const void* data, int len) {
	AnimHeader h;
	if (!data || len < static_cast<int>(sizeof(h))) return false;
	memcpy(&h, data, sizeof(h));
	return h.magic == kMagic && h.protocol == kProtocol && h.type == kAnim && h.count && h.count <= kMaxAnimDwords &&
		len == static_cast<int>(sizeof(h) + h.count * 4u);
}

bool AnimWireValid(const uint32_t* w, uint32_t n) {
	if (!w || n < 4 || n > kMaxAnimDwords) return false;
	uint32_t slots = 0;
	for (uint32_t i = 0; i < n;) {
		const uint32_t op = w[i] & 0xFFFF, sz = w[i] >> 16;
		if (!sz || i + sz > n) return false;
		auto slot = [&](uint32_t k) { return k < sz && w[i + k] < slots; };
		bool ok = false;
		switch (op) {
		case 0x03: ok = i == 0 && sz == 2 && w[i + 1] >= 1 && w[i + 1] <= kMaxPoseSlots; slots = ok ? w[i + 1] : 0; break;
		case 0x04: ok = i && sz == 2 && i + sz == n; break;                                 // terminator, last
		case 0x07: ok = i && sz == 7 && slot(4); break;                                      // clip by name
		case 0x08: ok = i && sz == 6 && slot(1) && slot(2) && slot(3); break;               // blend
		case 0x0A: case 0x0B: case 0x0D: ok = i && sz == 2 && slot(1); break;                // flip, mirror, bind pose
		case 0x0F: ok = i && sz >= 3 && sz <= 8 && slot(1) && slot(2); break;               // copy slot
		default: ok = false;
		}
		if (!ok) return false;
		if (op == 0x04) return true;
		i += sz;
	}
	return false;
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
