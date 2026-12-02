#pragma once
// Mod version. Both players must have the same one: the lobby says so if they differ.
#include <cstdint>
#include <cstdio>
#include <string>

namespace version {

constexpr uint32_t kMajor = 1, kMinor = 2, kPatch = 0;
constexpr uint32_t kCode = kMajor * 10000 + kMinor * 100 + kPatch;

inline std::string Name(uint32_t code = kCode) {
	char s[32];
	snprintf(s, sizeof(s), "%u.%u.%u", code / 10000, code / 100 % 100, code % 100);
	return s;
}

}  // namespace version
