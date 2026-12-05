#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>

#include <atomic>
#include <cstring>

#include "log.hpp"
#include "net/link.hpp"
#include "net/steam.hpp"
#include "version.hpp"

namespace net {

namespace {
constexpr uint64_t kHelloEveryMs = 1000, kTimeoutMs = 15000, kPingEveryMs = 1000;
}

bool Link::Start(const LinkConfig& cfg, uint64_t nowMs) {
	Stop();
	steam_ = cfg.peerIp.empty();
	name_ = cfg.name;
	if (steam_) {
		if (!steam::Init()) {
			Log("net: Steam is unavailable; set peer_ip in tlou-coop.ini for LAN play");
			return false;
		}
		if (name_.empty()) name_ = steam::MyName();
	} else {
		WSADATA wsa;
		if (WSAStartup(MAKEWORD(2, 2), &wsa)) return false;
		in_addr a{};
		if (inet_pton(AF_INET, cfg.peerIp.c_str(), &a) != 1) {
			Log("net: bad peer_ip \"%s\"", cfg.peerIp.c_str());
			WSACleanup();
			return false;
		}
		const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		sockaddr_in local{};
		local.sin_family = AF_INET;
		local.sin_port = htons(cfg.port);
		u_long nonBlocking = 1;
		if (s == INVALID_SOCKET || bind(s, reinterpret_cast<sockaddr*>(&local), sizeof(local)) || ioctlsocket(s, FIONBIO, &nonBlocking)) {
			Log("net: can't open UDP port %u (error %d)", cfg.port, WSAGetLastError());
			if (s != INVALID_SOCKET) closesocket(s);
			WSACleanup();
			return false;
		}
		sock_ = s;
		port_ = cfg.port;
		peerAddr_ = a.s_addr;
		peerPort_ = htons(cfg.peerPort);
		if (name_.empty()) name_ = "player";
	}
	static std::atomic<uint32_t> g_nextToken{ 1 };
	sessionToken_ = (static_cast<uint32_t>(GetTickCount64()) << 8) ^ g_nextToken.fetch_add(1, std::memory_order_relaxed);
	if (!sessionToken_) sessionToken_ = 1;
	peerToken_ = 0;
	state_ = State::Searching;
	lastHello_ = 0;
	lastHeard_ = nowMs;
	otherProtocolLogged_ = false;
	Log("net: searching (%s) as \"%s\", mod %s", steam_ ? "Steam" : cfg.peerIp.c_str(), name_.c_str(), version::Name(modVersion_).c_str());
	return true;
}

void Link::Stop() {
	if (state_ == State::Connected) SendTo(peer_, Make(kBye), true);
	if (steam_ && peer_) steam::Close(peer_);
	if (sock_ != ~uintptr_t(0)) {
		closesocket(static_cast<SOCKET>(sock_));
		WSACleanup();
		sock_ = ~uintptr_t(0);
	}
	if (state_ != State::Off) Log("net: off");
	state_ = State::Off;
	peer_ = 0;
	peerName_.clear();
	lastPoseSeq_ = lastAnimSeq_ = 0;
	peerToken_ = 0;
	otherVersion_ = 0;
	otherAt_ = 0;
	ping_ = -1;
	pongs_ = 0;
}

Packet Link::Make(uint8_t type) const {
	Packet p;
	p.type = type;
	p.modVersion = modVersion_;
	p.senderMs = static_cast<uint32_t>(GetTickCount64());
	p.chapterNode = node_;
	p.chapterTask = task_;
	if (type == kHello) {
		p.seq = sessionToken_;
		SetText(p, name_);
		p.target = joinSecret_;
	}
	return p;
}

void Link::SendTo(uint64_t steamId, const Packet& p, bool reliable) {
	if (steam_) {
		steam::Send(steamId, &p, sizeof(p), reliable);
	} else if (sock_ != ~uintptr_t(0)) {
		sockaddr_in to{};
		to.sin_family = AF_INET;
		to.sin_addr.s_addr = peerAddr_;
		to.sin_port = peerPort_;
		sendto(static_cast<SOCKET>(sock_), reinterpret_cast<const char*>(&p), sizeof(p), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
	}
}

void Link::Send(Packet p, bool reliable) {
	if (state_ != State::Connected) return;
	p.magic = kMagic;
	p.protocol = kProtocol;
	p.modVersion = modVersion_;
	p.seq = ++seq_;
	if (!p.senderMs) p.senderMs = static_cast<uint32_t>(GetTickCount64());
	if (!p.chapterNode) p.chapterNode = node_, p.chapterTask = task_;
	SendTo(peer_, p, reliable);
}

void Link::SendAnim(const uint32_t* list, uint32_t count, uint32_t senderMs) {
	if (state_ != State::Connected || !list || !count || count > kMaxAnimDwords) return;
	AnimHeader h;
	h.count = static_cast<uint16_t>(count);
	h.seq = ++animSeq_;
	h.senderMs = senderMs;
	std::vector<uint8_t> buf(sizeof(h) + count * 4);
	memcpy(buf.data(), &h, sizeof(h));
	memcpy(buf.data() + sizeof(h), list, count * 4);
	if (steam_) {
		steam::Send(peer_, buf.data(), static_cast<int>(buf.size()), false);
	} else if (sock_ != ~uintptr_t(0)) {
		sockaddr_in to{};
		to.sin_family = AF_INET;
		to.sin_addr.s_addr = peerAddr_;
		to.sin_port = peerPort_;
		sendto(static_cast<SOCKET>(sock_), reinterpret_cast<const char*>(buf.data()), static_cast<int>(buf.size()), 0,
			reinterpret_cast<sockaddr*>(&to), sizeof(to));
	}
}

void Link::OnAnim(const uint8_t* data, int len, uint64_t from) {
	if (state_ != State::Connected || (steam_ && from != peer_)) return;
	AnimHeader h;
	memcpy(&h, data, sizeof(h));
	// Unreliable: an older list arriving after a newer one is dropped (reset with the pose sequence).
	if (lastAnimSeq_ && static_cast<int32_t>(h.seq - lastAnimSeq_) <= 0) return;
	lastAnimSeq_ = h.seq;
	anim_.assign(reinterpret_cast<const uint32_t*>(data + sizeof(h)), reinterpret_cast<const uint32_t*>(data + len));
	animMs_ = h.senderMs;
	haveAnim_ = true;  // counts as heard after the receive loop (the tick's clock)
}

bool Link::TakeAnim(std::vector<uint32_t>& out, uint32_t& senderMs) {
	if (!haveAnim_) return false;
	haveAnim_ = false;
	out.swap(anim_);
	senderMs = animMs_;
	return true;
}

bool Link::ReceiveOne(Packet& p, uint64_t& from) {
	for (;;) {
		from = 0;
		bool other = false, ok = false;
		if (steam_) {
			std::vector<uint8_t> buf;
			if (!steam::Receive(buf, from)) return false;
			if (ValidAnimMessage(buf.data(), static_cast<int>(buf.size()))) {
				OnAnim(buf.data(), static_cast<int>(buf.size()), from);
				continue;
			}
			ok = Valid(buf.data(), static_cast<int>(buf.size()), &other);
			if (ok) memcpy(&p, buf.data(), sizeof(p));
		} else {
			if (sock_ == ~uintptr_t(0)) return false;
			char buf[sizeof(AnimHeader) + kMaxAnimDwords * 4];
			sockaddr_in src{};
			int srcLen = sizeof(src);
			const int n = recvfrom(static_cast<SOCKET>(sock_), buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&src), &srcLen);
			if (n == SOCKET_ERROR) {
				if (WSAGetLastError() == WSAECONNRESET) continue;  // ICMP "port unreachable": peer not up yet
				return false;
			}
			if (src.sin_addr.s_addr != peerAddr_ || src.sin_port != peerPort_) continue;
			if (ValidAnimMessage(buf, n)) {
				OnAnim(reinterpret_cast<const uint8_t*>(buf), n, 0);
				continue;
			}
			ok = Valid(buf, n, &other);
			if (ok) memcpy(&p, buf, sizeof(p));
		}
		if (ok) return true;
		if (other && !otherProtocolLogged_) {
			otherProtocolLogged_ = true;
			Log("net: a packet from another version of the mod (old tlou-together?) - both players need the same mod");
		}
	}
}

void Link::OnHello(const Packet& p, uint64_t from, uint64_t nowMs) {
	const std::string name = GetText(p);
	// Own lobby found by search: strangers without the code's secret are not connected.
	if (steam_ && lobby_ && lobbyHost_ && state_ != State::Connected && !Admit(secret_, p.target, steam::IsFriend(from))) {
		if (nowMs - lastLog_ >= 10000) {
			lastLog_ = nowMs;
			Log("net: %s is in the lobby without the code and is not a Steam friend - not connecting", name.c_str());
		}
		return;
	}
	// Guest of a lobby: only the owner counts.
	if (steam_ && lobby_ && !lobbyHost_ && owner_ && from != owner_) return;
	if (p.modVersion != modVersion_) {
		otherVersion_ = p.modVersion;
		otherAt_ = nowMs;
		if (nowMs - lastLog_ >= 10000) {
			lastLog_ = nowMs;
			Log("net: %s has mod %s, I have %s - not connecting", name.c_str(), version::Name(p.modVersion).c_str(),
				version::Name(modVersion_).c_str());
		}
		return;
	}
	if (state_ == State::Connected) {
		if (!steam_ || from == peer_) {
			lastHeard_ = nowMs;
			// Partner restarted before our 15 s timeout: reset pose sequence so seq=1.. is not dropped.
			if (p.seq && p.seq != peerToken_) {
				peerToken_ = p.seq;
				lastPoseSeq_ = lastAnimSeq_ = 0;
				ping_ = -1;
				pongs_ = 0;
				Log("net: %s restarted, resetting pose sequence", peerName_.c_str());
			}
			if (p.aux == 0) SendTo(peer_, [&] { Packet r = Make(kHello); r.aux = 1; return r; }(), false);  // they still search
		}
		return;
	}
	peer_ = from;
	peerName_ = !name.empty() ? name : steam_ ? steam::NameOf(from) : "partner";
	state_ = State::Connected;
	lastHeard_ = nowMs;
	lastPoseSeq_ = lastAnimSeq_ = 0;
	peerToken_ = p.seq;
	ping_ = -1;
	pongs_ = 0;
	Log("net: connected to %s", peerName_.c_str());
	SendTo(peer_, Make(kHello), true);  // so they know at once too
}

void Link::Lost(const char* why) {
	Log("net: %s %s, searching again", peerName_.c_str(), why);
	state_ = State::Searching;
	peer_ = 0;
	lastHello_ = 0;
	ping_ = -1;
	pongs_ = 0;
}

std::vector<Packet> Link::Tick(uint64_t nowMs) {
	std::vector<Packet> out;
	PollLobby(nowMs);
	if (state_ == State::Off) return out;
	if (state_ == State::Searching && nowMs - lastHello_ >= kHelloEveryMs) {
		lastHello_ = nowMs;
		const Packet hello = Make(kHello);
		if (!steam_) {
			SendTo(0, hello, false);
		} else if (lobby_ && !lobbyHost_) {
			if (owner_) SendTo(owner_, hello, false);
		} else if (lobby_ && lobbyHost_) {
			// Everyone in the own lobby: Steam accepts messages from non-friends only after we wrote first.
			const uint64_t me = steam::MyId();
			for (uint64_t id : steam::LobbyMembers(lobby_))
				if (id != me) SendTo(id, hello, false);
		} else {
			for (uint64_t id : steam::FriendsInThisGame()) SendTo(id, hello, false);
		}
	}
	Packet p;
	uint64_t from = 0;
	struct AnimHeard {
		Link& l;
		uint64_t now;
		~AnimHeard() { if (l.haveAnim_ && l.state_ == State::Connected) l.lastHeard_ = now; }
	} animHeard{ *this, nowMs };
	while (ReceiveOne(p, from)) {
		if (p.type == kHello) {
			OnHello(p, from, nowMs);
			continue;
		}
		if (state_ != State::Connected || (steam_ && from != peer_)) continue;
		lastHeard_ = nowMs;
		switch (p.type) {
		case kBye:
			// The host of the lobby we joined left: leave too (after this tick).
			if (lobby_ && !lobbyHost_) leaveAfterTick_ = true;
			Lost("left");
			continue;
		case kPing: {
			Packet r = Make(kPong);
			r.target = p.target;
			SendTo(peer_, r, false);
			continue;
		}
		case kPong:
			// The first answer includes session setup: not counted.
			if (pongs_++ > 0 && p.target && p.target <= nowMs && nowMs - p.target < 10000) {
				const int rtt = static_cast<int>(nowMs - p.target);
				ping_ = ping_ < 0 ? rtt : (ping_ * 3 + rtt) / 4;
			}
			continue;
		case kPose:
			// Unreliable: drop poses that arrive after a newer one.
			if (lastPoseSeq_ && static_cast<int32_t>(p.seq - lastPoseSeq_) <= 0) continue;
			lastPoseSeq_ = p.seq;
			break;
		default:
			break;
		}
		out.push_back(p);
	}
	if (state_ == State::Connected && nowMs - lastPing_ >= kPingEveryMs) {
		lastPing_ = nowMs;
		Packet ping = Make(kPing);
		ping.target = nowMs;
		SendTo(peer_, ping, false);
	}
	if (state_ == State::Connected && nowMs - lastHeard_ > kTimeoutMs) Lost("sent nothing for 15 s");
	if (leaveAfterTick_) {
		leaveAfterTick_ = false;
		Log("net: the lobby host left, leaving the lobby too");
		Leave();
	}
	return out;
}

bool Link::Host() const {
	if (lobby_) return lobbyHost_;
	if (steam_) return steam::MyId() > peer_;
	return port_ < ntohs(peerPort_);
}

std::string Link::LobbyOwnerName() const { return lobby_ ? steam::NameOf(steam::LobbyOwner(lobby_)) : std::string(); }

void Link::CreateLobby(const LinkConfig& cfg, uint64_t nowMs) {
	if (lobby_ || lobbyCall_) return;
	LinkConfig steamCfg = cfg;
	steamCfg.peerIp.clear();  // lobbies are Steam only
	if (!Start(steamCfg, nowMs)) {
		lobbyFailure_ = 1;
		return;
	}
	if (!steam::HasLobbies()) {
		lobbyFailure_ = 1;
		return;
	}
	lobbyCall_ = steam::CreateLobby();
	lobbyCallKind_ = 1;
	lobbyFailure_ = 0;
	if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&secret_), sizeof(secret_), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
		secret_ = static_cast<uint32_t>(GetTickCount64() * 2654435761u);
	secret_ = (secret_ & 0xFFFFF) | 1;  // 20 bits, never 0
	Log("net: creating a lobby");
}

void Link::JoinLobby(LobbyKey key, const LinkConfig& cfg, uint64_t nowMs) {
	if (!key.lobby || key.lobby == lobby_) return;
	Leave();
	LinkConfig steamCfg = cfg;
	steamCfg.peerIp.clear();
	if (!Start(steamCfg, nowMs) || !steam::HasLobbies()) {
		lobbyFailure_ = 2;
		return;
	}
	joinSecret_ = key.secret;
	lobbyCall_ = steam::JoinLobby(key.lobby);
	lobbyCallKind_ = 2;
	lobbyFailure_ = 0;
	Log("net: joining a lobby");
}

void Link::Leave() {
	if (lobby_) {
		steam::LeaveLobby(lobby_);
		Log("net: left the lobby");
	}
	lobby_ = lobbyCall_ = owner_ = 0;
	lobbyHost_ = false;
	joinSecret_ = 0;
	Stop();
}

void Link::Invite() { steam::InviteDialog(lobby_); }

void Link::PollLobby(uint64_t nowMs) {
	if (!lobbyCall_) return;
	uint64_t lobby = 0;
	const int r = lobbyCallKind_ == 1 ? steam::LobbyCreated(lobbyCall_, lobby) : steam::LobbyEntered(lobbyCall_, lobby);
	if (r == 0) return;
	lobbyCall_ = 0;
	if (r < 0) {
		lobbyFailure_ = lobbyCallKind_;
		Stop();
		return;
	}
	lobby_ = lobby;
	lobbyHost_ = lobbyCallKind_ == 1;
	lastHello_ = 0;  // greet at once
	(void)nowMs;
	if (lobbyHost_) {
		steam::SetLobbyData(lobby_, "tlou-coop", version::Name(modVersion_).c_str());
		Log("net: lobby created; opening the Steam invite window");
		Invite();
	} else {
		owner_ = steam::LobbyOwner(lobby_);
		Log("net: joined %s's lobby", steam::NameOf(owner_).c_str());
	}
}

}  // namespace net
