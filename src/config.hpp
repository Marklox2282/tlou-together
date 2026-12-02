#pragma once
// tlou-coop.ini next to the game. Created with comments on first run.
#include <cstdint>
#include <string>

struct Config {
	std::string name;              // shown to the partner; empty = Steam name
	std::string peerIp;            // empty = Steam; an IP = direct UDP (LAN / tests)
	uint16_t port = 7777, peerPort = 7777;
	bool sharedDeath = true;       // partner died -> reload own checkpoint too
	bool enemiesSeePartner = true; // enemies attack the partner's copy
	bool partnerOutline = true;    // outline the partner through walls when far
	bool puppetMode = false;       // the copy is put exactly where the partner is every frame (no walking of its own)
	bool simulateEmpty = false;    // test: pretend the level has no NPC spawners (no ordinary copy)
	bool autoUpdate = true;        // download signed updates at game start
	bool followChapter = true;     // guest loads the host's chapter when it differs
};

// Parse ini text (pure: used by tests).
Config ParseConfig(const std::string& text);
// Read the file; writes a commented default file if it does not exist.
Config LoadConfig(const std::wstring& path);
