#pragma once
// Connection to the partner: Steam (lobby by code/invite, or F8 to any friend in the game) or direct
// UDP (LAN, tests). Not thread-safe: the mod calls it only from the game's frame (main thread).
#include <cstdint>
#include <string>
#include <vector>

#include "net/protocol.hpp"

namespace net {

enum class State { Off, Searching, Connected };

struct LinkConfig {
	std::string name;    // empty: Steam name
	std::string peerIp;  // empty: Steam
	uint16_t port = 7777, peerPort = 7777;
};

class Link {
public:
	explicit Link(uint32_t modVersion) : modVersion_(modVersion) {}
	~Link() { Stop(); }
	Link(const Link&) = delete;
	Link& operator=(const Link&) = delete;

	// Search: Steam friends who are in this game and also searching (F8), or the UDP peer.
	bool Start(const LinkConfig& cfg, uint64_t nowMs);
	void Stop();                       // says bye, closes; leaves no lobby
	void CreateLobby(const LinkConfig& cfg, uint64_t nowMs);
	void JoinLobby(LobbyKey key, const LinkConfig& cfg, uint64_t nowMs);
	void Leave();                      // leave the lobby and stop
	void Invite();                     // Steam overlay invite window for the own lobby

	// Receives everything; returns the partner's packets (hello/ping handled inside, old poses dropped).
	std::vector<Packet> Tick(uint64_t nowMs);
	// Fills magic, version, seq and the own chapter; unreliable by default.
	void Send(Packet p, bool reliable = false);
	void SetChapter(uint64_t node, uint64_t task) { node_ = node, task_ = task; }
	// The own animation list (unreliable); the partner's newest one since the last call (false: none).
	void SendAnim(const uint32_t* list, uint32_t count, uint32_t senderMs);
	bool TakeAnim(std::vector<uint32_t>& out, uint32_t& senderMs);

	State GetState() const { return state_; }
	bool Connected() const { return state_ == State::Connected; }
	// Who leads (host): the lobby owner; without a lobby the bigger Steam id / the smaller UDP port.
	bool Host() const;
	const std::string& PeerName() const { return peerName_; }
	int Ping() const { return ping_; }  // ms round trip, -1 unknown
	// A partner with another mod version knocked in the last 15 s (0: none). They are not connected.
	uint32_t PeerOtherVersion(uint64_t nowMs) const { return otherVersion_ && nowMs - otherAt_ < 15000 ? otherVersion_ : 0; }

	uint64_t Lobby() const { return lobby_; }
	bool LobbyHost() const { return lobbyHost_; }
	bool LobbyBusy() const { return lobbyCall_ != 0; }
	int LobbyFailure() const { return lobbyFailure_; }  // 0 none, 1 not created, 2 not joined
	std::string Code() const { return lobbyHost_ && lobby_ ? LobbyCode({ lobby_, secret_ }) : std::string(); }
	std::string LobbyOwnerName() const;

private:
	void SendTo(uint64_t steamId, const Packet& p, bool reliable);
	bool ReceiveOne(Packet& p, uint64_t& from);
	void OnAnim(const uint8_t* data, int len, uint64_t from);
	void OnHello(const Packet& p, uint64_t from, uint64_t nowMs);
	void Lost(const char* why);
	void PollLobby(uint64_t nowMs);
	Packet Make(uint8_t type) const;

	uint32_t modVersion_;
	std::string name_;
	State state_ = State::Off;
	bool steam_ = false;
	uintptr_t sock_ = ~uintptr_t(0);
	uint32_t peerAddr_ = 0;
	uint16_t port_ = 0, peerPort_ = 0;
	uint64_t peer_ = 0;                // partner's Steam id
	std::string peerName_;
	uint64_t node_ = 0, task_ = 0;
	uint32_t seq_ = 0, lastPoseSeq_ = 0, sessionToken_ = 0, peerToken_ = 0;
	uint64_t lastHello_ = 0, lastHeard_ = 0, lastPing_ = 0, lastLog_ = 0;
	int ping_ = -1, pongs_ = 0;
	uint32_t otherVersion_ = 0;
	uint64_t otherAt_ = 0;
	bool otherProtocolLogged_ = false;
	uint32_t animSeq_ = 0, lastAnimSeq_ = 0, animMs_ = 0;
	std::vector<uint32_t> anim_;
	bool haveAnim_ = false;
	// lobby
	uint64_t lobby_ = 0, lobbyCall_ = 0, owner_ = 0;
	int lobbyCallKind_ = 0, lobbyFailure_ = 0;
	bool lobbyHost_ = false, leaveAfterTick_ = false;
	uint32_t secret_ = 0, joinSecret_ = 0;
};

}  // namespace net
