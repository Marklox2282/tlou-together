#pragma once
// The MULTIPLAYER item in the game's own main menu and pause menu. It takes the place of the
// "QUIT TO LIBRARY" item that the PC version hides: the mod shows it, renames it in the game's
// language (English or Russian) and opens the game's yes/no window with the lobby instead of quitting.
// Also the on-screen notes (the game's HUD message).
#include <cstdint>
#include <string>
#include "locator.hpp"

namespace menu {

// What the lobby window shows (asked from the game's menu thread).
struct Lobby {
	bool inLobby = false;     // in a Steam lobby, or connected/searching without one (F8)
	bool busy = false;        // a lobby is being created / joined
	bool host = false;        // the own lobby
	bool connected = false;
	std::string partner;      // partner's name when connected
	std::string owner;        // owner of someone else's lobby
	std::string code;         // the own lobby's code
	std::string clipboardCode;  // a valid lobby code found in the clipboard ("" none)
	bool codeError = false;   // tried to join by code without a code in the clipboard
	int failure = 0;          // 1 lobby not created, 2 not joined
	uint32_t version = 0, otherVersion = 0;  // own mod version; partner's when different (0 none)
};

enum class Action { None, CreateLobby, JoinByCode, Invite, GoToPartner, Leave };

using LobbyFn = Lobby (*)();
using ActionFn = void (*)(Action);   // called from the game's menu thread

bool Install(LobbyFn lobby, ActionFn action);  // false: a hook failed, the item stays hidden
void OnFrame();      // frame thread: registers the item's description once
void SetLocator(locator::Target t);
void ScriptTick();   // every script call (cheap): notes and reopening the window, main thread only
bool Russian();      // the game's text is Russian

// A note on screen, in the game's language; "%s" in the text is replaced by `name`. Any thread.
void Notify(const char* en, const char* ru, const std::string& name = {});

}  // namespace menu
