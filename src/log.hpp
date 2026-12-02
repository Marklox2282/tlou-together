#pragma once
#include <string>

// tlou-coop.log next to the game (the previous run is kept as tlou-coop.prev.log).
void OpenLog(const std::wstring& path);
void Log(const char* fmt, ...);
void CloseLog();

// Full path of a file next to the game's exe (empty if unknown).
std::wstring GameDirFile(const wchar_t* name);
