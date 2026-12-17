#pragma once
#include <string>

// tlou-together-3.log next to the game (the previous run is kept as tlou-together-3.prev.log).
void OpenLog(const std::wstring& path);
void Log(const char* fmt, ...);
void CloseLog();

// Full path of a file next to the game's exe (empty if unknown).
std::wstring GameDirFile(const wchar_t* name);
