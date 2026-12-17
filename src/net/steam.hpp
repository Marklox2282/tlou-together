#pragma once
// The game's own steam_api64.dll, flat API, looked up by name (same calls as TLOU2-Coop).
#include <cstdint>
#include <string>
#include <vector>

namespace steam {

bool Init();            // false: no Steam (then only UDP works). Safe to call often.
bool Ready();
bool HasLobbies();

uint64_t MyId();
std::string MyName();
std::string NameOf(uint64_t id);
bool IsFriend(uint64_t id);
std::vector<uint64_t> FriendsInThisGame();

// Messages on our channel. Unreliable for poses, reliable for events.
void Send(uint64_t to, const void* data, int len, bool reliable);
// One message; false when empty. from: sender's Steam id.
bool Receive(std::vector<uint8_t>& out, uint64_t& from);
void Close(uint64_t peer);

// Lobbies: Create/Join return an API call handle, polled with CallResult.
uint64_t CreateLobby();
uint64_t JoinLobby(uint64_t lobby);
void LeaveLobby(uint64_t lobby);
uint64_t LobbyOwner(uint64_t lobby);
std::vector<uint64_t> LobbyMembers(uint64_t lobby);
void SetLobbyData(uint64_t lobby, const char* key, const char* value);
void InviteDialog(uint64_t lobby);
// 0 pending, 1 done ok (out filled), -1 failed.
int LobbyCreated(uint64_t call, uint64_t& lobby);
int LobbyEntered(uint64_t call, uint64_t& lobby);

// A lobby invite accepted in Steam (in game, or "+connect_lobby" on the command line). Once.
uint64_t TakeInvite();

}  // namespace steam
