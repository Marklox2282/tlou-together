#pragma once
// Mod version. Both players must have the same one.
#include <cstdint>
#include <cstdio>
#include <string>

namespace version {

constexpr uint32_t kMajor = 4, kMinor = 1, kPatch = 0;
constexpr uint32_t kCode = kMajor * 10000 + kMinor * 100 + kPatch;
// "dev": local build in the game folder only; "test": trial release; "": stable (only when the user says so).
constexpr const char* kChannel = "dev";

inline std::string Name(uint32_t code = kCode) {
	char s[48];
	snprintf(s, sizeof(s), "%u.%u.%u%s%s", code / 10000, code / 100 % 100, code % 100, *kChannel ? "-" : "", kChannel);
	return s;
}

}  // namespace version
