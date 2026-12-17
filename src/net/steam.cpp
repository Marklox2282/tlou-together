#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <cstring>
#include <cstdlib>

#include "log.hpp"
#include "net/steam.hpp"

namespace steam {

namespace {

struct Api {
	bool tried = false, ok = false;
	void *friends = nullptr, *user = nullptr, *msgs = nullptr, *utils = nullptr, *mm = nullptr;
	uint32_t appId = 0;
	const char* (*GetPersonaName)(void*) = nullptr;
	uint64_t (*GetSteamID)(void*) = nullptr;
	int (*GetFriendCount)(void*, int) = nullptr;
	uint64_t (*GetFriendByIndex)(void*, int, int) = nullptr;
	bool (*GetFriendGamePlayed)(void*, uint64_t, void*) = nullptr;
	int (*GetFriendRelationship)(void*, uint64_t) = nullptr;
	const char* (*GetFriendPersonaName)(void*, uint64_t) = nullptr;
	uint32_t (*GetAppID)(void*) = nullptr;
	void (*IdentSet)(void*, uint64_t) = nullptr;
	uint64_t (*IdentGet)(const void*) = nullptr;
	int (*SendToUser)(void*, const void*, const void*, uint32_t, int, int) = nullptr;
	int (*RecvOnChannel)(void*, int, void**, int) = nullptr;
	bool (*CloseSession)(void*, const void*) = nullptr;
	void (*MsgRelease)(void*) = nullptr;
	uint64_t (*CreateLobby)(void*, int, int) = nullptr;
	uint64_t (*JoinLobby)(void*, uint64_t) = nullptr;
	void (*LeaveLobby)(void*, uint64_t) = nullptr;
	uint64_t (*GetLobbyOwner)(void*, uint64_t) = nullptr;
	int (*GetNumLobbyMembers)(void*, uint64_t) = nullptr;
	uint64_t (*GetLobbyMember)(void*, uint64_t, int) = nullptr;
	bool (*SetLobbyData)(void*, uint64_t, const char*, const char*) = nullptr;
	void (*InviteDialog)(void*, uint64_t) = nullptr;
	bool (*CallDone)(void*, uint64_t, bool*) = nullptr;
	bool (*CallResult)(void*, uint64_t, void*, int, int, bool*) = nullptr;
	void (*RegisterCallback)(void*, int) = nullptr;
} g;

struct Ident { uint8_t raw[136]; };  // SteamNetworkingIdentity
struct FriendGameInfo { uint64_t gameId; uint32_t ip; uint16_t gamePort, queryPort; uint64_t lobby; };
constexpr int kFriendFlagImmediate = 0x04;
constexpr int kSendUnreliable = 1 | 32;  // UnreliableNoNagle | AutoRestartBrokenSession
constexpr int kSendReliable = 8 | 32;    // Reliable | AutoRestartBrokenSession
constexpr int kChannel = 9;              // old tlou-together used 7: different channel, no cross-talk
constexpr int kLobbyJoinRequested = 333, kLobbyCreated = 513, kLobbyEnter = 504;

// GameLobbyJoinRequested_t through an object laid out like steamworks' CCallbackBase.
std::atomic<uint64_t> g_invite{ 0 };
class CallbackBase {
public:
	virtual void Run(void* param) = 0;
	virtual void Run(void* param, bool ioFailure, uint64_t call) = 0;
	virtual int GetCallbackSizeBytes() = 0;
	uint8_t flags = 0;
	int callback = 0;
};
struct LobbyJoinRequested { uint64_t lobby, friendId; };
class InviteCallback final : public CallbackBase {
public:
	void Run(void* param) override { g_invite = static_cast<const LobbyJoinRequested*>(param)->lobby; }
	void Run(void* param, bool, uint64_t) override { Run(param); }
	int GetCallbackSizeBytes() override { return sizeof(LobbyJoinRequested); }
} g_inviteCallback;

template <typename T>
void Sym(HMODULE m, const char* name, T& out) { out = reinterpret_cast<T>(GetProcAddress(m, name)); }

Ident MakeIdent(uint64_t id) {
	Ident i{};
	g.IdentSet(i.raw, id);
	return i;
}

}  // namespace

bool Init() {
	if (g.tried) return g.ok;
	g.tried = true;
	const HMODULE m = GetModuleHandleW(L"steam_api64.dll");
	if (!m) {
		Log("steam: steam_api64.dll is not loaded");
		return false;
	}
	void* (*friends)() = nullptr, *(*user)() = nullptr, *(*msgs)() = nullptr, *(*utils)() = nullptr, *(*mm)() = nullptr,
		*(*nutils)() = nullptr;
	void (*initRelay)(void*) = nullptr;
	Sym(m, "SteamAPI_SteamFriends_v017", friends);
	Sym(m, "SteamAPI_SteamUser_v021", user);
	Sym(m, "SteamAPI_SteamNetworkingMessages_SteamAPI_v002", msgs);
	Sym(m, "SteamAPI_SteamUtils_v010", utils);
	Sym(m, "SteamAPI_SteamMatchmaking_v009", mm);
	Sym(m, "SteamAPI_SteamNetworkingUtils_SteamAPI_v004", nutils);
	Sym(m, "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess", initRelay);
	Sym(m, "SteamAPI_ISteamFriends_GetPersonaName", g.GetPersonaName);
	Sym(m, "SteamAPI_ISteamUser_GetSteamID", g.GetSteamID);
	Sym(m, "SteamAPI_ISteamFriends_GetFriendCount", g.GetFriendCount);
	Sym(m, "SteamAPI_ISteamFriends_GetFriendByIndex", g.GetFriendByIndex);
	Sym(m, "SteamAPI_ISteamFriends_GetFriendGamePlayed", g.GetFriendGamePlayed);
	Sym(m, "SteamAPI_ISteamFriends_GetFriendRelationship", g.GetFriendRelationship);
	Sym(m, "SteamAPI_ISteamFriends_GetFriendPersonaName", g.GetFriendPersonaName);
	Sym(m, "SteamAPI_ISteamUtils_GetAppID", g.GetAppID);
	Sym(m, "SteamAPI_SteamNetworkingIdentity_SetSteamID64", g.IdentSet);
	Sym(m, "SteamAPI_SteamNetworkingIdentity_GetSteamID64", g.IdentGet);
	Sym(m, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser", g.SendToUser);
	Sym(m, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel", g.RecvOnChannel);
	Sym(m, "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser", g.CloseSession);
	Sym(m, "SteamAPI_SteamNetworkingMessage_t_Release", g.MsgRelease);
	Sym(m, "SteamAPI_ISteamMatchmaking_CreateLobby", g.CreateLobby);
	Sym(m, "SteamAPI_ISteamMatchmaking_JoinLobby", g.JoinLobby);
	Sym(m, "SteamAPI_ISteamMatchmaking_LeaveLobby", g.LeaveLobby);
	Sym(m, "SteamAPI_ISteamMatchmaking_GetLobbyOwner", g.GetLobbyOwner);
	Sym(m, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", g.GetNumLobbyMembers);
	Sym(m, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex", g.GetLobbyMember);
	Sym(m, "SteamAPI_ISteamMatchmaking_SetLobbyData", g.SetLobbyData);
	Sym(m, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog", g.InviteDialog);
	Sym(m, "SteamAPI_ISteamUtils_IsAPICallCompleted", g.CallDone);
	Sym(m, "SteamAPI_ISteamUtils_GetAPICallResult", g.CallResult);
	Sym(m, "SteamAPI_RegisterCallback", g.RegisterCallback);
	if (!friends || !user || !msgs || !utils || !g.GetPersonaName || !g.GetSteamID || !g.GetFriendCount ||
		!g.GetFriendByIndex || !g.GetFriendGamePlayed || !g.GetFriendPersonaName || !g.GetAppID || !g.IdentSet ||
		!g.IdentGet || !g.SendToUser || !g.RecvOnChannel || !g.CloseSession || !g.MsgRelease) {
		Log("steam: steam_api64 is missing exports");
		return false;
	}
	g.friends = friends();
	g.user = user();
	g.msgs = msgs();
	g.utils = utils();
	if (!g.friends || !g.user || !g.msgs || !g.utils) {
		Log("steam: interfaces unavailable (is Steam running?)");
		return false;
	}
	g.appId = g.GetAppID(g.utils);
	if (mm && g.CreateLobby && g.JoinLobby && g.LeaveLobby && g.GetLobbyOwner && g.GetNumLobbyMembers && g.GetLobbyMember &&
		g.SetLobbyData && g.InviteDialog && g.CallDone && g.CallResult)
		g.mm = mm();
	if (!g.mm) Log("steam: lobbies unavailable");
	if (g.RegisterCallback) {
		g_inviteCallback.callback = kLobbyJoinRequested;
		g.RegisterCallback(&g_inviteCallback, kLobbyJoinRequested);
	}
	if (nutils && initRelay)
		if (void* nu = nutils()) initRelay(nu);
	g.ok = true;
	Log("steam: ready, app %u", g.appId);
	return true;
}

bool Ready() { return g.ok; }
bool HasLobbies() { return g.ok && g.mm; }
uint64_t MyId() { return g.ok ? g.GetSteamID(g.user) : 0; }
std::string MyName() { return g.ok ? g.GetPersonaName(g.friends) : std::string(); }
std::string NameOf(uint64_t id) {
	const char* n = g.ok && id ? g.GetFriendPersonaName(g.friends, id) : nullptr;
	return n ? n : "";
}
bool IsFriend(uint64_t id) { return g.ok && g.GetFriendRelationship && id && g.GetFriendRelationship(g.friends, id) == 3; }

std::vector<uint64_t> FriendsInThisGame() {
	std::vector<uint64_t> out;
	if (!g.ok) return out;
	const int n = g.GetFriendCount(g.friends, kFriendFlagImmediate);
	for (int i = 0; i < n && i < 2000; ++i) {
		const uint64_t id = g.GetFriendByIndex(g.friends, i, kFriendFlagImmediate);
		FriendGameInfo info{};
		if (id && g.GetFriendGamePlayed(g.friends, id, &info) && (info.gameId & 0xFFFFFF) == g.appId) out.push_back(id);
	}
	return out;
}

void Send(uint64_t to, const void* data, int len, bool reliable) {
	if (!g.ok || !to) return;
	const Ident id = MakeIdent(to);
	g.SendToUser(g.msgs, id.raw, data, static_cast<uint32_t>(len), reliable ? kSendReliable : kSendUnreliable, kChannel);
}

bool Receive(std::vector<uint8_t>& out, uint64_t& from) {
	if (!g.ok) return false;
	void* msg = nullptr;
	if (g.RecvOnChannel(g.msgs, kChannel, &msg, 1) != 1 || !msg) return false;
	const auto* m = static_cast<const uint8_t*>(msg);
	const auto* data = *reinterpret_cast<const uint8_t* const*>(m + 0x00);  // m_pData
	const int len = *reinterpret_cast<const int*>(m + 0x08);                // m_cbSize
	from = g.IdentGet(m + 0x10);                                            // m_identityPeer
	out.assign(data, data + (len > 0 && len < 4096 ? len : 0));
	g.MsgRelease(msg);
	return true;
}

void Close(uint64_t peer) {
	if (!g.ok || !peer) return;
	const Ident id = MakeIdent(peer);
	g.CloseSession(g.msgs, id.raw);
}

uint64_t CreateLobby() { return HasLobbies() ? g.CreateLobby(g.mm, 2 /* public: a code works for non-friends */, 2) : 0; }
uint64_t JoinLobby(uint64_t lobby) { return HasLobbies() ? g.JoinLobby(g.mm, lobby) : 0; }
void LeaveLobby(uint64_t lobby) {
	if (HasLobbies() && lobby) g.LeaveLobby(g.mm, lobby);
}
uint64_t LobbyOwner(uint64_t lobby) { return HasLobbies() && lobby ? g.GetLobbyOwner(g.mm, lobby) : 0; }
std::vector<uint64_t> LobbyMembers(uint64_t lobby) {
	std::vector<uint64_t> out;
	if (!HasLobbies() || !lobby) return out;
	const int n = g.GetNumLobbyMembers(g.mm, lobby);
	for (int i = 0; i < n && i < 8; ++i)
		if (const uint64_t id = g.GetLobbyMember(g.mm, lobby, i)) out.push_back(id);
	return out;
}
void SetLobbyData(uint64_t lobby, const char* key, const char* value) {
	if (HasLobbies() && lobby) g.SetLobbyData(g.mm, lobby, key, value);
}
void InviteDialog(uint64_t lobby) {
	if (HasLobbies() && lobby) g.InviteDialog(g.friends, lobby);
}

int LobbyCreated(uint64_t call, uint64_t& lobby) {
	bool failed = false;
	if (!HasLobbies() || !call) return -1;
	if (!g.CallDone(g.utils, call, &failed)) return 0;
	struct { int32_t result; uint64_t lobby; } r{};  // LobbyCreated_t
	if (!g.CallResult(g.utils, call, &r, sizeof(r), kLobbyCreated, &failed) || failed || r.result != 1 || !r.lobby) {
		Log("steam: lobby not created (result %d)", r.result);
		return -1;
	}
	lobby = r.lobby;
	return 1;
}

int LobbyEntered(uint64_t call, uint64_t& lobby) {
	bool failed = false;
	if (!HasLobbies() || !call) return -1;
	if (!g.CallDone(g.utils, call, &failed)) return 0;
	struct { uint64_t lobby; uint32_t permissions; bool locked; uint32_t response; } r{};  // LobbyEnter_t
	if (!g.CallResult(g.utils, call, &r, sizeof(r), kLobbyEnter, &failed) || failed || r.response != 1) {
		Log("steam: lobby not joined (response %u)", r.response);
		return -1;
	}
	lobby = r.lobby;
	return 1;
}

uint64_t TakeInvite() {
	static bool commandLineChecked = false;
	if (!commandLineChecked) {
		commandLineChecked = true;
		const char* cmd = GetCommandLineA();
		if (const char* p = cmd ? strstr(cmd, "+connect_lobby") : nullptr)
			if (const uint64_t lobby = _strtoui64(p + strlen("+connect_lobby"), nullptr, 10)) return lobby;
	}
	return g_invite.exchange(0);
}

}  // namespace steam
