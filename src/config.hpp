#pragma once
// tlou-together-4.ini next to the game. Created with comments on first run.
// A key is added here only together with the feature that uses it.
#include <cstdint>
#include <string>

struct Config {
	std::string name;    // shown to the partner; empty = Steam name
	std::string peerIp;  // empty = Steam; an IP = direct UDP (LAN, tests)
	uint16_t port = 7777, peerPort = 7777;
};

// Parse ini text (pure: used by tests).
Config ParseConfig(const std::string& text);
// Read the file; writes a commented default file if it does not exist.
Config LoadConfig(const std::wstring& path);
